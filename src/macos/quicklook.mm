// SPDX-License-Identifier: GPL-2.0-or-later
#include "quicklook.h"

#include "kitemviews/kitemlistcontainer.h"
#include "kitemviews/kitemlistcontroller.h"
#include "kitemviews/kitemlistview.h"
#include "views/dolphinview.h"

#include <QCoreApplication>
#include <QKeyEvent>
#include <QPointer>

#import <AppKit/AppKit.h>
#import <QuickLookUI/QuickLookUI.h>
#import <objc/runtime.h>

static char controllerKey;

static NSArray<NSURL *> *localPreviewItems(const QList<QUrl> &urls)
{
    NSMutableArray<NSURL *> *items = [NSMutableArray arrayWithCapacity:urls.size()];
    for (const QUrl &url : urls) {
        if (!url.isLocalFile()) {
            return nil;
        }
        [items addObject:url.toNSURL()];
    }
    return items;
}

// Quick Look asks the key window's responder chain for its data source.
// Keep Qt's window delegate and the rest of the responder chain intact.
@interface DolphinQuickLookController : NSResponder <QLPreviewPanelDataSource, QLPreviewPanelDelegate>
{
    QPointer<DolphinView> m_source;
    QPointer<KItemListContainer> m_list;
    QMetaObject::Connection m_sourceDestroyed;
}
@property(nonatomic, weak) NSWindow *owner;
@property(nonatomic, strong) id keyMonitor;
@property(nonatomic, copy) NSArray<NSURL *> *items;
- (void)setSource:(DolphinView *)source;
@end

@implementation DolphinQuickLookController
- (void)setSource:(DolphinView *)source
{
    QObject::disconnect(m_sourceDestroyed);
    m_source = source;
    m_list = source ? qobject_cast<KItemListContainer *>(source->focusProxy()) : nullptr;
    if (source) {
        // A tab can disappear without NSWindowWillClose, and Cocoa may defer
        // closing a Qt window while Quick Look is still opening.
        __weak DolphinQuickLookController *weakSelf = self;
        m_sourceDestroyed = QObject::connect(source, &QObject::destroyed, QCoreApplication::instance(), [weakSelf] {
            DolphinQuickLookController *controller = weakSelf;
            QLPreviewPanel *panel = [QLPreviewPanel sharedPreviewPanel];
            if (controller && panel.currentController == controller) {
                [panel orderOut:nil];
            }
        });
    }
}

- (void)stopMonitoring
{
    if (self.keyMonitor) {
        [NSEvent removeMonitor:self.keyMonitor];
        self.keyMonitor = nil;
    }
}

- (void)ownerWillClose:(NSNotification *)note
{
    [self stopMonitoring];
    NSWindow *owner = note.object;
    QLPreviewPanel *panel = [QLPreviewPanel sharedPreviewPanel];
    if (panel.currentController == self) {
        [panel orderOut:nil];
        panel.delegate = nil;
        panel.dataSource = nil;
    }
    if (owner.nextResponder == self) {
        owner.nextResponder = self.nextResponder;
    }
    self.items = nil;
    [self setSource:nullptr];
    [panel updateController];
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    objc_setAssociatedObject(owner, &controllerKey, nil, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
}

- (BOOL)acceptsPreviewPanelControl:(QLPreviewPanel *)panel
{
    return self.items.count > 0;
}

- (void)beginPreviewPanelControl:(QLPreviewPanel *)panel
{
    panel.dataSource = self;
    panel.delegate = self;
    [self stopMonitoring];
    // Quick Look can consume Space and Escape before consulting its delegate.
    // Restrict the local handler to the key panel that we currently control.
    __weak DolphinQuickLookController *weakSelf = self;
    self.keyMonitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent *(NSEvent *event) {
        DolphinQuickLookController *controller = weakSelf;
        if (controller && event.window == panel && panel.keyWindow && panel.currentController == controller
            && [controller previewPanel:panel handleEvent:event]) {
            return nil;
        }
        return event;
    }];
}

- (void)endPreviewPanelControl:(QLPreviewPanel *)panel
{
    [self stopMonitoring];
    panel.delegate = nil;
    panel.dataSource = nil;
    self.items = nil;
    [self setSource:nullptr];
}

- (NSInteger)numberOfPreviewItemsInPreviewPanel:(QLPreviewPanel *)panel
{
    return self.items.count;
}

- (id<QLPreviewItem>)previewPanel:(QLPreviewPanel *)panel previewItemAtIndex:(NSInteger)index
{
    return index >= 0 && (NSUInteger)index < self.items.count ? self.items[index] : nil;
}

- (BOOL)navigateListWithKey:(Qt::Key)key repeat:(BOOL)repeat panel:(QLPreviewPanel *)panel
{
    // The native panel holds key focus. Verify where the owner would restore its focus.
    if (!m_source || !m_list || !m_source->isActive() || !m_list->isVisible() || m_source->focusProxy() != m_list.data()
        || m_source->window()->focusWidget() != m_list.data() || m_source->selectionMode()) {
        return NO;
    }
    auto *controller = m_list->controller();
    auto *listView = controller->view();
    if (!listView || listView->isEditingRole() || controller->isSearchAsYouTypeActive()
        || ![self.items isEqualToArray:localPreviewItems(m_source->selectedItems().urlList())]) {
        return NO;
    }

    QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier, QString(), repeat);
    controller->processEvent(&event, listView->transform());
    if (m_source && m_list && panel.visible && panel.currentController == self) {
        NSArray<NSURL *> *items = localPreviewItems(m_source->selectedItems().urlList());
        if (items.count && ![self.items isEqualToArray:items]) {
            self.items = items;
            [panel reloadData];
            panel.currentPreviewItemIndex = 0;
        }
    }
    return YES;
}

- (BOOL)previewPanel:(QLPreviewPanel *)panel handleEvent:(NSEvent *)event
{
    const auto modifiers = NSEventModifierFlagShift | NSEventModifierFlagControl | NSEventModifierFlagOption | NSEventModifierFlagCommand;
    if (event.type != NSEventTypeKeyDown || (event.modifierFlags & modifiers)) {
        return NO;
    }
    NSString *characters = event.charactersIgnoringModifiers;
    if ([characters isEqualToString:@" "] || [characters isEqualToString:@"\x1b"]) {
        if (!event.isARepeat) {
            [panel orderOut:nil];
            if (NSApp.active && self.owner.visible) {
                [self.owner makeKeyAndOrderFront:nil];
            }
        }
        return YES;
    }
    if (characters.length == 1 && event.window == panel && panel.keyWindow && panel.currentController == self) {
        const unichar character = [characters characterAtIndex:0];
        if (character == NSUpArrowFunctionKey || character == NSDownArrowFunctionKey) {
            return [self navigateListWithKey:character == NSUpArrowFunctionKey ? Qt::Key_Up : Qt::Key_Down repeat:event.isARepeat panel:panel];
        }
    }
    return NO;
}
@end

void MacQuickLook::toggle(DolphinView *source, const QList<QUrl> &urls)
{
    NSArray<NSURL *> *items = localPreviewItems(urls);
    if (!source || !items.count) {
        return;
    }
    NSView *view = (__bridge NSView *)reinterpret_cast<void *>(source->window()->winId());
    NSWindow *owner = view.window;
    if (!owner) {
        return;
    }
    DolphinQuickLookController *controller = objc_getAssociatedObject(owner, &controllerKey);
    QLPreviewPanel *panel = [QLPreviewPanel sharedPreviewPanel];
    if (controller && panel.visible && panel.currentController == controller) {
        [panel orderOut:nil];
        return;
    }
    if (!controller) {
        controller = [[DolphinQuickLookController alloc] init];
        controller.owner = owner;
        controller.nextResponder = owner.nextResponder;
        objc_setAssociatedObject(owner, &controllerKey, controller, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
        owner.nextResponder = controller;
        [[NSNotificationCenter defaultCenter] addObserver:controller
                                                 selector:@selector(ownerWillClose:)
                                                     name:NSWindowWillCloseNotification
                                                   object:owner];
    }
    [controller setSource:source];
    controller.items = items;
    [panel updateController];
    // The panel can acquire its controller only once it has been ordered front.
    [panel makeKeyAndOrderFront:nil];
    if (panel.currentController == controller) {
        [panel reloadData];
        panel.currentPreviewItemIndex = 0;
    }
}
