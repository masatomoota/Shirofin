// SPDX-License-Identifier: GPL-2.0-or-later
#include "config-dolphin.h"
#include "dolphinmainwindow.h"
#include "dolphinplacesmodelsingleton.h"
#include "dolphinviewcontainer.h"
#include "macos/dragposition.h"
#include "macos/terminal.h"
#include "macos/terminaldirectory.h"
#include "views/dolphinview.h"

#include <KActionCollection>
#include <KConfigGroup>
#include <KHamburgerMenu>
#include <KIconTheme>
#include <KLocalizedString>
#include <KSharedConfig>
#include <KStandardAction>
#include <KUrlComboBox>
#include <KXMLGUIFactory>
#include <QAccessible>
#include <QApplication>
#include <QDockWidget>
#include <QGraphicsSceneMouseEvent>
#include <QLabel>
#include <QLibraryInfo>
#include <QLineEdit>
#include <QMenuBar>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScreen>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QWindow>

#include <algorithm>
#include <memory>

#import <AppKit/AppKit.h>
#import <QuickLookUI/QuickLookUI.h>

class MacQuickLookTest : public QObject
{
    Q_OBJECT
public:
    static void initMain()
    {
        KIconTheme::initTheme();
    }

private Q_SLOTS:
    void initTestCase();
    void init();
    void windowMenuBar();
    void externalTerminal();
    void capacityBarRecommendationMatchesUrl();
    void windowColorSchemeMenu();
    void appearanceOnAvailableScreens();
    void returnInTextInputsDoesNotTriggerRename();
    void multiFileDragOrigin();
    void previewListNavigation();
    void previewSelection_data();
    void previewSelection();

private:
    QTemporaryDir dir;
    std::unique_ptr<DolphinMainWindow> window;
};

void MacQuickLookTest::previewSelection_data()
{
    QTest::addColumn<int>("dismiss");
    QTest::newRow("space") << int(Qt::Key_Space);
    QTest::newRow("escape") << int(Qt::Key_Escape);
    QTest::newRow("owner-close") << 0;
}

void MacQuickLookTest::capacityBarRecommendationMatchesUrl()
{
    const auto *model = DolphinPlacesModelSingleton::instance().placesModel();
    const auto *base = static_cast<const KFilePlacesModel *>(model);
    int rowsWithUrl = 0;
    int rowsWithoutUrl = 0;

    for (int row = 0; row < model->rowCount(); ++row) {
        const QModelIndex index = model->index(row, 0);
        const QUrl url = index.data(KFilePlacesModel::UrlRole).toUrl();
        const bool actual = index.data(KFilePlacesModel::CapacityBarRecommendedRole).toBool();
        const bool baseline = base->KFilePlacesModel::data(index, KFilePlacesModel::CapacityBarRecommendedRole).toBool();
        if (!url.isValid() || url.scheme().isEmpty()) {
            ++rowsWithoutUrl;
            QVERIFY2(!actual, "Capacity bar must be disabled for rows without a valid URL scheme");
        } else {
            ++rowsWithUrl;
            QCOMPARE(actual, baseline);
        }
    }

    QVERIFY(rowsWithUrl > 0);
    qInfo() << "Places capacity role rows with URL:" << rowsWithUrl << "without URL:" << rowsWithoutUrl;
}

void MacQuickLookTest::init()
{
    QTest::failOnWarning(QRegularExpression(QStringLiteral("Cell requested for row .*out of bounds|Table representation column count is out of sync")));
}

void MacQuickLookTest::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    KLocalizedString::setApplicationDomain("dolphin");
    QVERIFY(dir.isValid());
    QImage image(48, 32, QImage::Format_RGB32);
    image.fill(Qt::blue);
    QVERIFY(image.save(dir.filePath(QStringLiteral("テスト #.png"))));
    window = std::make_unique<DolphinMainWindow>();
    window->openDirectories(QList<QUrl>{QUrl::fromLocalFile(dir.path())}, false);
    window->show();
    // Cocoa starts forwarding Qt accessibility events only after a native
    // accessibility query. Exercise this path even without a screen reader.
    NSView *nativeView = reinterpret_cast<NSView *>(window->winId());
    [nativeView accessibilityFocusedUIElement];
    QVERIFY(QAccessible::isActive());
    QTRY_COMPARE(window->activeViewContainer()->view()->itemsCount(), 1);
    [NSApp activate];
    NSWindow *owner = nativeView.window;
    [owner makeKeyAndOrderFront:nil];
    if (!QTest::qWaitForWindowActive(window.get()) && !NSApp.active) {
        qInfo() << "Unable to activate test window:" << owner.visible << owner.keyWindow
                << QString::fromNSString(NSWorkspace.sharedWorkspace.frontmostApplication.bundleIdentifier);
        QSKIP("Quick Look needs the foreground macOS session");
    }
    QVERIFY(window->isActiveWindow());
}

void MacQuickLookTest::windowMenuBar()
{
    auto *actions = window->actionCollection();
    auto *toggle = actions->action(KStandardAction::name(KStandardAction::ShowMenubar));
    auto *hamburger = qobject_cast<KHamburgerMenu *>(actions->action(KStandardAction::name(KStandardAction::HamburgerMenu)));
    QVERIFY(toggle && hamburger);
    auto *bar = window->menuBar();
    qInfo() << "Menubar native/hidden, toggle visible/checked/shortcut:" << bar->isNativeMenuBar() << bar->isHidden()
            << toggle->isVisible() << toggle->isChecked() << toggle->shortcut().toString(QKeySequence::NativeText);
    QVERIFY(toggle->isVisible());
    QCOMPARE(toggle->shortcut(), QKeySequence(Qt::META | Qt::Key_M));
    QVERIFY(!bar->isNativeMenuBar());
    QVERIFY(!toggle->isChecked());
    QVERIFY(bar->isHidden());
    QVERIFY(!bar->actions().isEmpty());
    const auto systemMenuCount = NSApp.mainMenu.numberOfItems;
    QVERIFY(systemMenuCount >= bar->actions().size());
    // XMLGUI can remove and reinsert menus when the toolbar is customised.
    QMenu probe(QStringLiteral("DolphinMenuProbe"));
    bar->insertMenu(bar->actions().constFirst(), &probe);
    QTRY_VERIFY([NSApp.mainMenu itemWithTitle:@"DolphinMenuProbe"] != nil);
    bar->removeAction(probe.menuAction());
    QTRY_VERIFY([NSApp.mainMenu itemWithTitle:@"DolphinMenuProbe"] == nil);
    QToolButton *button = nullptr;
    for (auto *candidate : window->findChildren<QToolButton *>()) {
        if (candidate->defaultAction() == hamburger && candidate->isVisible()) {
            button = candidate;
            break;
        }
    }
    QVERIFY(button);
    bool advertised = false;
    QObject context;
    QTimer::singleShot(0, &context, [&]() {
        if (auto *popup = button->menu()) {
            for (auto *entry : popup->actions()) {
                if (entry->menu() && entry->menu()->actions().value(0) == toggle) {
                    advertised = entry->isVisible() && toggle->isEnabled() && toggle->isVisible();
                    break;
                }
            }
            popup->close();
        }
    });
    hamburger->trigger();
    QTRY_VERIFY(advertised);
    toggle->trigger();
    QTRY_VERIFY(bar->isVisible());
    QVERIFY(bar->height() > 0);
    QVERIFY(toggle->isChecked());
    QTRY_VERIFY(!button->isVisible());
    QCOMPARE(NSApp.mainMenu.numberOfItems, systemMenuCount);
    const auto group = KSharedConfig::openConfig()->group(QStringLiteral("MainWindow"));
    QCOMPARE(group.readEntry("MenuBar", QString()), QStringLiteral("Enabled"));
    auto *settings = qobject_cast<QMenu *>(window->guiFactory()->container(QStringLiteral("settings"), window.get()));
    QVERIFY(settings && settings->actions().contains(toggle));
    toggle->trigger();
    QTRY_VERIFY(!bar->isVisible());
    QVERIFY(!toggle->isChecked());
    QTRY_VERIFY(button->isVisible());
    QCOMPARE(group.readEntry("MenuBar", QString()), QStringLiteral("Disabled"));
    QCOMPARE(NSApp.mainMenu.numberOfItems, systemMenuCount);
    QTest::keyClick(window.get(), Qt::Key_M, Qt::MetaModifier);
    QTRY_VERIFY(bar->isVisible());
    QTest::keyClick(window.get(), Qt::Key_M, Qt::MetaModifier);
    QTRY_VERIFY(bar->isHidden());
}

void MacQuickLookTest::externalTerminal()
{
    auto *actions = window->actionCollection();
    auto *panel = actions->action(QStringLiteral("show_terminal_panel"));
    auto *open = actions->action(QStringLiteral("open_terminal"));
    auto *here = actions->action(QStringLiteral("open_terminal_here"));
    QVERIFY(panel && open && here);
    QVERIFY(!panel->isCheckable());
    QVERIFY(!window->findChild<QDockWidget *>(QStringLiteral("terminalDock")));
    QVERIFY(!actions->action(QStringLiteral("focus_terminal_panel")));
    QVERIFY(!actions->action(QStringLiteral("switch_terminal_url_sync")));
    QCOMPARE(panel->text(), MacTerminal::applicationName());
    QCOMPARE(panel->shortcut(), QKeySequence(Qt::Key_F4));
    QCOMPARE(open->shortcut(), QKeySequence(Qt::SHIFT | Qt::Key_F4));
    QCOMPARE(here->shortcut(), QKeySequence(Qt::SHIFT | Qt::ALT | Qt::Key_F4));
    QVERIFY(actions->action(QStringLiteral("panels"))->menu()->actions().contains(panel));

    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString name = root.filePath(QStringLiteral("日本 語 #%"));
    const QString moved = root.filePath(QStringLiteral("moved"));
    QVERIFY(QDir().mkdir(name));
    MacTerminalDirectory original(name);
    QVERIFY(original.matches(original.path().constData()));
    QVERIFY(QDir().rename(name, moved));
    QVERIFY(!original.matches(original.path().constData()));
    QVERIFY(QFile::link(moved, name));
    QVERIFY(!original.matches(original.path().constData()));
    QVERIFY(QFile::remove(name));
    QFile replacement(name);
    QVERIFY(replacement.open(QIODevice::WriteOnly | QIODevice::NewOnly));
    replacement.close();
    QVERIFY(!original.matches(original.path().constData()));
    QVERIFY(replacement.remove());
    QVERIFY(QDir().mkdir(name));
    QVERIFY(!original.matches(original.path().constData()));

    // Check routing without starting a shell in the normal regression suite.
    QVERIFY(disconnect(open, &QAction::triggered, window.get(), nullptr));
    QSignalSpy launched(open, &QAction::triggered);
    QTest::keyClick(window.get(), Qt::Key_F4);
    QTRY_COMPARE(launched.size(), 1);
    QTest::keyClick(window.get(), Qt::Key_F4, Qt::ShiftModifier);
    QTRY_COMPARE(launched.size(), 2);

    QObject context;
    QString error;
    const auto fail = [&](const QString &message) {
        error = message;
    };
    for (const auto &url : {QUrl(QStringLiteral("smb://server/share")), QUrl(QStringLiteral("file://server/path")),
                            QUrl::fromLocalFile(dir.filePath(QStringLiteral("テスト #.png"))), QUrl::fromLocalFile(dir.filePath(QStringLiteral("missing")))}) {
        error.clear();
        MacTerminal::open(url, &context, fail);
        QTRY_VERIFY(!error.isEmpty());
    }
}

void MacQuickLookTest::appearanceOnAvailableScreens()
{
    auto *handle = window->windowHandle();
    QVERIFY(handle);
    auto *view = window->activeViewContainer()->view();
    view->selectAll();
    const auto selection = view->selectedItems().urlList();
    QCOMPARE(selection.size(), 1);

    const auto initialGeometry = window->geometry();
    const auto initialAppearance = NSApp.appearance;
    const auto restore = qScopeGuard([&] {
        NSApp.appearance = initialAppearance;
        window->setGeometry(initialGeometry);
    });
    window->resize(890, 570);
    const auto screens = QGuiApplication::screens();
    QVERIFY(!screens.isEmpty());
    for (QScreen *screen : screens) {
        window->move(screen->availableGeometry().center() - QPoint(window->width() / 2, window->height() / 2));
        QTRY_COMPARE(handle->screen(), screen);
        QTRY_VERIFY(screen->availableGeometry().contains(window->frameGeometry().center()));
        qInfo() << "Display" << screens.indexOf(screen) << "scale" << screen->devicePixelRatio();
        for (auto name : {NSAppearanceNameDarkAqua, NSAppearanceNameAqua, NSAppearanceNameDarkAqua}) {
            // Change only the test application. The OS preference is untouched.
            const bool dark = [name isEqualToString:NSAppearanceNameDarkAqua];
            NSApp.appearance = [NSAppearance appearanceNamed:name];
            QTRY_COMPARE(window->palette().window().color().lightness() < 128, dark);
            const QImage image = QIcon::fromTheme(QStringLiteral("go-up")).pixmap(QSize(22, 22), handle->devicePixelRatio()).toImage();
            int pixels = 0;
            int lightness = 0;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    const auto color = image.pixelColor(x, y);
                    if (color.alpha() > 190) {
                        ++pixels;
                        lightness += color.lightness();
                    }
                }
            }
            QVERIFY(pixels > 0);
            QCOMPARE(lightness / pixels > 128, dark);
            QCOMPARE(view->selectedItems().urlList(), selection);
        }
    }
}

void MacQuickLookTest::windowColorSchemeMenu()
{
    const auto menuActionName = QStringLiteral("window_color_sheme");
    auto *menuAction = window->actionCollection()->action(menuActionName);
    auto *settings = qobject_cast<QMenu *>(window->guiFactory()->container(QStringLiteral("settings"), window.get()));
    QVERIFY(settings && menuAction && menuAction->menu());
    QVERIFY(settings->actions().contains(menuAction));

    const auto schemeAction = [](const QAction *menuAction, const QString &name) -> QAction * {
        const auto actions = menuAction->menu()->actions();
        const auto match = std::find_if(actions.cbegin(), actions.cend(), [&](const auto *action) {
            return action->objectName() == name;
        });
        return match != actions.cend() ? *match : nullptr;
    };
    const auto systemName = QStringLiteral("mac_color_scheme_system");
    const auto darkName = QStringLiteral("mac_color_scheme_BreezeDark");
    const auto lightName = QStringLiteral("mac_color_scheme_BreezeLight");
    auto *system = schemeAction(menuAction, systemName);
    auto *dark = schemeAction(menuAction, darkName);
    auto *light = schemeAction(menuAction, lightName);
    QVERIFY(system && dark && light);
    QVERIFY(system->isCheckable() && dark->isCheckable() && light->isCheckable());
    auto *originalScheme = system;
    for (auto *action : menuAction->menu()->actions()) {
        if (action->isChecked()) {
            originalScheme = action;
            break;
        }
    }

    const auto originalAppearance = NSApp.appearance;
    NSWindow *nativeWindow = reinterpret_cast<NSView *>(window->winId()).window;
    QVERIFY(nativeWindow);
    const auto restore = qScopeGuard([&] {
        originalScheme->trigger();
        NSApp.appearance = originalAppearance;
        [nativeWindow makeKeyAndOrderFront:nil];
    });
    const auto group = KSharedConfig::openConfig()->group(QStringLiteral("UiSettings"));
    const auto checkAppearance = [](DolphinMainWindow *window, NSWindow *nativeWindow, bool isDark) {
        const NSAppearanceName name = isDark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua;
        QTRY_VERIFY([NSApp.effectiveAppearance.name isEqualToString:name]);
        QTRY_VERIFY([nativeWindow.effectiveAppearance.name isEqualToString:name]);
        QTRY_COMPARE(QApplication::palette().window().color().lightness() < 128, isDark);
        QTRY_COMPARE(window->activeViewContainer()->view()->palette().base().color().lightness() < 128, isDark);
    };

    system->trigger();
    QTRY_VERIFY(NSApp.appearance == nil);
    QCOMPARE(group.readEntry("ColorScheme", QString()), QString());
    // Override only this test application's appearance while in system mode.
    NSApp.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    checkAppearance(window.get(), nativeWindow, false);

    dark->trigger();
    QTRY_VERIFY(dark->isChecked() && !system->isChecked() && !light->isChecked());
    QVERIFY(NSApp.appearance != nil);
    QCOMPARE(group.readEntry("ColorScheme", QString()), QStringLiteral("BreezeDark"));
    checkAppearance(window.get(), nativeWindow, true);

    auto secondWindow = std::make_unique<DolphinMainWindow>();
    secondWindow->openDirectories(QList<QUrl>{QUrl::fromLocalFile(dir.path())}, false);
    secondWindow->show();
    NSWindow *secondNativeWindow = reinterpret_cast<NSView *>(secondWindow->winId()).window;
    QVERIFY(secondNativeWindow);
    auto *secondMenu = secondWindow->actionCollection()->action(menuActionName);
    QVERIFY(secondMenu && secondMenu->menu());
    auto *secondDark = schemeAction(secondMenu, darkName);
    auto *secondLight = schemeAction(secondMenu, lightName);
    auto *secondSystem = schemeAction(secondMenu, systemName);
    QVERIFY(secondDark && secondLight && secondSystem);
    QVERIFY(secondDark->isChecked());
    checkAppearance(secondWindow.get(), secondNativeWindow, true);

    secondLight->trigger();
    QTRY_VERIFY(light->isChecked() && secondLight->isChecked() && !dark->isChecked() && !secondDark->isChecked());
    QVERIFY(NSApp.appearance != nil);
    QCOMPARE(group.readEntry("ColorScheme", QString()), QStringLiteral("BreezeLight"));
    checkAppearance(window.get(), nativeWindow, false);
    checkAppearance(secondWindow.get(), secondNativeWindow, false);

    system->trigger();
    QTRY_VERIFY(NSApp.appearance == nil);
    QTRY_VERIFY(system->isChecked() && secondSystem->isChecked() && !light->isChecked() && !secondLight->isChecked());
    QCOMPARE(group.readEntry("ColorScheme", QString()), QString());
    for (const bool isDark : {true, false}) {
        NSApp.appearance = [NSAppearance appearanceNamed:isDark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        checkAppearance(window.get(), nativeWindow, isDark);
        checkAppearance(secondWindow.get(), secondNativeWindow, isDark);
        QVERIFY(system->isChecked() && secondSystem->isChecked());
        QCOMPARE(group.readEntry("ColorScheme", QString()), QString());
    }
}

void MacQuickLookTest::multiFileDragOrigin()
{
    QGraphicsSceneMouseEvent event(QEvent::GraphicsSceneMouseMove);
    const QPoint hotSpot(33, 0);
    QCOMPARE(MacDrag::multiFileHotSpot(event, hotSpot), hotSpot);
    QWidget viewport(window.get());
    viewport.setGeometry(30, 70, 200, 100);
    event.setWidget(&viewport);
    const auto *native = reinterpret_cast<NSView *>(window->winId());
    const auto size = native.bounds.size;
    // A list viewport is inset from the Cocoa source by the toolbars and panels.
    for (const QPoint point : {QPoint(5, 10), QPoint(120, 85)}) {
        event.setScreenPos(viewport.mapToGlobal(point));
        const QPoint actual = MacDrag::multiFileHotSpot(event, hotSpot);
        if (QLibraryInfo::version() == QVersionNumber(6, 12, 1)) {
            const QPoint content = viewport.pos() + point;
            const QPoint origin(qRound(content.x() * size.width / window->width()), qRound(content.y() * size.height / window->height()));
            QCOMPARE(actual + hotSpot, origin);
        } else {
            QCOMPARE(actual, hotSpot);
        }
    }
}

void MacQuickLookTest::previewListNavigation()
{
    QVERIFY(QTest::qWaitForWindowActive(window.get()));
    QTemporaryDir images;
    QVERIFY(images.isValid());
    const QUrl first = QUrl::fromLocalFile(images.filePath(QStringLiteral("a.png")));
    const QUrl middle = QUrl::fromLocalFile(images.filePath(QStringLiteral("b.png")));
    const QUrl last = QUrl::fromLocalFile(images.filePath(QStringLiteral("c.png")));
    QImage image(48, 32, QImage::Format_RGB32);
    image.fill(Qt::blue);
    for (const auto &url : {first, middle, last}) {
        QVERIFY(image.save(url.toLocalFile()));
    }

    auto *container = window->activeViewContainer();
    const auto originalUrl = container->url();
    const auto originalMode = container->view()->viewMode();
    QLPreviewPanel *panel = nil;
    const auto restoreView = [&] {
        [panel orderOut:nil];
        container->setUrl(originalUrl);
        container->setViewMode(originalMode);
    };
    auto restore = qScopeGuard(restoreView);
    container->setUrl(QUrl::fromLocalFile(images.path()));
    container->setViewMode(DolphinView::DetailsView);
    auto *view = container->view();
    view->setSortRole(QByteArrayLiteral("text"));
    view->setSortOrder(Qt::AscendingOrder);
    view->setGroupedSorting(false);
    QTRY_COMPARE(view->itemsCount(), 3);
    view->setFocus();
    QTRY_VERIFY(!view->handleSpaceAsNormalKey());
    auto *list = QApplication::focusWidget();
    QTest::keyClick(list, Qt::Key_End);
    QTest::keyClick(list, Qt::Key_Home);
    QCOMPARE(view->selectedItems().urlList(), QList<QUrl>{first});

    QTest::keyClick(list, Qt::Key_Space);
    QVERIFY([QLPreviewPanel sharedPreviewPanelExists]);
    panel = [QLPreviewPanel sharedPreviewPanel];
    QTRY_VERIFY(panel.visible && panel.keyWindow);
    QTRY_COMPARE(QUrl::fromNSURL(panel.currentPreviewItem.previewItemURL), first);
    const auto sendPanelKey = [panel](unichar key, unsigned short keyCode, NSEventModifierFlags flags = 0, bool repeat = false) {
        NSString *characters = [NSString stringWithCharacters:&key length:1];
        [NSApp sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:flags timestamp:0 windowNumber:panel.windowNumber
                                           context:nil characters:characters charactersIgnoringModifiers:characters isARepeat:repeat keyCode:keyCode]];
    };
    // Quick Look can ignore keys during its native opening animation.
    QTest::qWait(400);
    const auto arrowFlags = NSEventModifierFlagNumericPad | NSEventModifierFlagFunction;
    sendPanelKey(NSUpArrowFunctionKey, 126, arrowFlags);
    QCOMPARE(view->selectedItems().urlList(), QList<QUrl>{first});
    sendPanelKey(NSDownArrowFunctionKey, 125, arrowFlags | NSEventModifierFlagShift);
    QCOMPARE(view->selectedItems().urlList(), QList<QUrl>{first});

    sendPanelKey(NSDownArrowFunctionKey, 125, arrowFlags);
    QTRY_COMPARE(view->selectedItems().urlList(), QList<QUrl>{middle});
    QTRY_COMPARE(QUrl::fromNSURL(panel.currentPreviewItem.previewItemURL), middle);
    sendPanelKey(NSDownArrowFunctionKey, 125, arrowFlags, true);
    QTRY_COMPARE(view->selectedItems().urlList(), QList<QUrl>{last});
    QTRY_COMPARE(QUrl::fromNSURL(panel.currentPreviewItem.previewItemURL), last);
    sendPanelKey(NSDownArrowFunctionKey, 125, arrowFlags, true);
    QCOMPARE(view->selectedItems().urlList(), QList<QUrl>{last});
    QCOMPARE(QUrl::fromNSURL(panel.currentPreviewItem.previewItemURL), last);

    sendPanelKey(NSUpArrowFunctionKey, 126, arrowFlags);
    QTRY_COMPARE(view->selectedItems().urlList(), QList<QUrl>{middle});
    QTRY_COMPARE(QUrl::fromNSURL(panel.currentPreviewItem.previewItemURL), middle);
    QVERIFY(panel.visible && panel.keyWindow);
    sendPanelKey(0x1b, 53);
    QTRY_VERIFY(!panel.visible);
    QVERIFY(QTest::qWaitForWindowActive(window.get()));
    QTRY_COMPARE(QApplication::focusWidget(), list);
    QTest::keyClick(list, Qt::Key_Down);
    QCOMPARE(view->selectedItems().urlList(), QList<QUrl>{last});

    // Quick Look's own left/right browsing still applies when previewing a selection.
    view->selectAll();
    const auto selection = view->selectedItems().urlList();
    QCOMPARE(selection, (QList<QUrl>{first, middle, last}));
    QTest::keyClick(list, Qt::Key_Space);
    QTRY_VERIFY(panel.visible && panel.keyWindow);
    QTRY_COMPARE(QUrl::fromNSURL(panel.currentPreviewItem.previewItemURL), first);
    QTest::qWait(400);
    sendPanelKey(NSRightArrowFunctionKey, 124, arrowFlags);
    QTRY_COMPARE(QUrl::fromNSURL(panel.currentPreviewItem.previewItemURL), middle);
    QCOMPARE(view->selectedItems().urlList(), selection);
    sendPanelKey(NSLeftArrowFunctionKey, 123, arrowFlags);
    QTRY_COMPARE(QUrl::fromNSURL(panel.currentPreviewItem.previewItemURL), first);
    QCOMPARE(view->selectedItems().urlList(), selection);

    QLineEdit editor(window.get());
    editor.show();
    editor.setFocus();
    QTRY_COMPARE(window->focusWidget(), static_cast<QWidget *>(&editor));
    QVERIFY(panel.keyWindow);
    sendPanelKey(NSUpArrowFunctionKey, 126, arrowFlags);
    QCOMPARE(view->selectedItems().urlList(), selection);
    sendPanelKey(0x1b, 53);
    QTRY_VERIFY(!panel.visible);
    QVERIFY(QTest::qWaitForWindowActive(window.get()));
    QTRY_COMPARE(QApplication::focusWidget(), static_cast<QWidget *>(&editor));

    restoreView();
    restore.dismiss();
    QTRY_COMPARE(container->view()->itemsCount(), 1);
}

// Keep the same owner between cases, just as when opening another preview in Finder.
// Closing the last window between cases can hand foreground focus to another app.
void MacQuickLookTest::previewSelection()
{
    QFETCH(int, dismiss);
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowActive(window.get()));
    auto *view = window->activeViewContainer()->view();
    view->setFocus();
    QTRY_VERIFY(!view->handleSpaceAsNormalKey());
    view->selectAll();
    const auto urls = view->selectedItems().urlList();
    QCOMPARE(urls.size(), 1);
#if !HAVE_BALOO
    auto *dock = window->findChild<QDockWidget *>(QStringLiteral("infoDock"));
    QVERIFY(dock && dock->widget());
    const auto labels = dock->widget()->findChildren<QLabel *>();
    QTRY_VERIFY(std::any_of(labels.cbegin(), labels.cend(), [&urls](QLabel *label) {
        return label->text() == urls.first().fileName();
    }));
#endif
    QSignalSpy requests(view, &DolphinView::quickLookRequested);
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Space);
    QCOMPARE(requests.count(), 1);
    QVERIFY(!view->selectionMode());
    QVERIFY([QLPreviewPanel sharedPreviewPanelExists]);
    QLPreviewPanel *panel = [QLPreviewPanel sharedPreviewPanel];
    QTRY_VERIFY_WITH_TIMEOUT(panel.visible, 2000);
    QTRY_COMPARE(QUrl::fromNSURL(panel.currentPreviewItem.previewItemURL), urls.first());
    QTRY_VERIFY(panel.keyWindow);
    if (dismiss == 0) {
        QVERIFY(panel.currentController && panel.dataSource);
        window.reset();
        QTRY_VERIFY(!panel.visible);
        QTRY_VERIFY(!panel.dataSource);
        return;
    }
    // The system ignores a key sent during the native opening animation.
    QTest::qWait(400);
    [NSApp sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:panel.windowNumber
                                       context:nil characters:@" " charactersIgnoringModifiers:@" " isARepeat:YES keyCode:49]];
    QVERIFY(panel.visible);
    NSString *key = dismiss == Qt::Key_Space ? @" " : @"\x1b";
    [NSApp sendEvent:[NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:panel.windowNumber
                                       context:nil characters:key charactersIgnoringModifiers:key isARepeat:NO keyCode:dismiss == Qt::Key_Space ? 49 : 53]];
    QTRY_VERIFY(!panel.visible);
    QVERIFY2(QTest::qWaitForWindowActive(window.get()), "The file list did not regain focus");
    QCOMPARE(view->selectedItems().urlList(), urls);
}

void MacQuickLookTest::returnInTextInputsDoesNotTriggerRename()
{
    QVERIFY(window);
    auto *container = window->activeViewContainer();
    auto *view = container->view();
    auto *renameAction = window->actionCollection()->action(KStandardAction::name(KStandardAction::RenameFile));
    QVERIFY(renameAction);
    const auto originalShortcuts = renameAction->shortcuts();
    const auto restore = qScopeGuard([&] { renameAction->setShortcuts(originalShortcuts); });
    renameAction->setShortcuts({QKeySequence(Qt::Key_Return), QKeySequence(Qt::Key_Enter), QKeySequence(Qt::Key_F2)});
    QSignalSpy renameTriggered(renameAction, &QAction::triggered);

    view->selectAll();
    QTRY_VERIFY(renameAction->isEnabled());
    auto *navigator = container->urlNavigator();
    QVERIFY(navigator);
    navigator->setUrlEditable(true);
    auto *location = navigator->editor()->lineEdit();
    QVERIFY(location);
    location->setFocus();
    QTRY_VERIFY(location->hasFocus());
    QTemporaryDir destination;
    QVERIFY(destination.isValid());
    location->setText(destination.path());
    QTest::keyClick(location, Qt::Key_Return);
    QCOMPARE(renameTriggered.count(), 0);
    QTRY_COMPARE(view->url(), QUrl::fromLocalFile(destination.path()));
    container->setUrl(QUrl::fromLocalFile(dir.path()));
    QTRY_COMPARE(view->itemsCount(), 1);

    view->selectAll();
    container->setFilterBarVisible(true);
    QTRY_VERIFY(qobject_cast<QLineEdit *>(QApplication::focusWidget()));
    auto *filter = qobject_cast<QLineEdit *>(QApplication::focusWidget());
    QVERIFY(filter != location && container->isAncestorOf(filter));
    filter->setText(QStringLiteral("テスト"));
    QTRY_VERIFY(renameAction->isEnabled());
    QTest::keyClick(filter, Qt::Key_Enter, Qt::KeypadModifier);
    QCOMPARE(renameTriggered.count(), 0);
    QTRY_VERIFY(!view->handleSpaceAsNormalKey());
    QCOMPARE(filter->text(), QStringLiteral("テスト"));
    container->setFilterBarVisible(false);

    view->selectAll();
    container->setSearchBarVisible(true);
    container->setFocusToSearchBar();
    QTRY_VERIFY(qobject_cast<QLineEdit *>(QApplication::focusWidget()));
    auto *search = qobject_cast<QLineEdit *>(QApplication::focusWidget());
    QVERIFY(search != location && search != filter && container->isAncestorOf(search));
    QTRY_VERIFY(renameAction->isEnabled());
    QSignalSpy accepted(search, &QLineEdit::returnPressed);
    QSignalSpy previews(view, &DolphinView::quickLookRequested);
    QTest::keyClicks(search, "a b");
    QCOMPARE(search->text(), QStringLiteral("a b"));
    QCOMPARE(previews.count(), 0);
    QTest::keyClick(search, Qt::Key_Return);
    QCOMPARE(accepted.count(), 1);
    QCOMPARE(renameTriggered.count(), 0);
    QTRY_VERIFY(isSearchUrl(view->url()));
    container->setSearchBarVisible(false);
    container->setUrl(QUrl::fromLocalFile(dir.path()));
    QTRY_COMPARE(view->itemsCount(), 1);

    view->selectAll();
    view->setFocus();
    QTRY_VERIFY(!view->handleSpaceAsNormalKey());
    QTRY_VERIFY(renameAction->isEnabled());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
    QCOMPARE(renameTriggered.count(), 1);
    QTRY_VERIFY(qobject_cast<QTextEdit *>(QApplication::focusWidget()));
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Return);
    QTRY_VERIFY(!view->handleSpaceAsNormalKey());
    QCOMPARE(renameTriggered.count(), 1);
}

QTEST_MAIN(MacQuickLookTest)
#include "macquicklooktest.moc"
