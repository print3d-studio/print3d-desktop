#include "PrintedMenuBar.hpp"

#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include <utility>

// Built without ARC, like the app's other Objective-C++: what is kept is retained and released by hand.
@interface PrintedMenuBarTarget : NSObject
- (void)clicked:(id)sender;
@end

namespace {
NSStatusItem*                                               g_item   = nil;
PrintedMenuBarTarget*                                       g_target = nil;
std::function<void(const Slic3r::GUI::PrintedMenuBarRect&)> g_on_click;
id                                                          g_global_monitor = nil;
id                                                          g_local_monitor  = nil;
} // namespace

@implementation PrintedMenuBarTarget
- (void)clicked:(id)sender
{
    if (g_item == nil || !g_on_click)
        return;
    NSStatusBarButton* button = g_item.button;
    NSWindow*          win    = button.window;
    if (win == nil)
        return;
    // Cocoa counts up from the bottom of the main screen; wx counts down from its top.
    const NSRect r      = [win convertRectToScreen:[button convertRect:button.bounds toView:nil]];
    const CGFloat top   = NSMaxY([NSScreen screens].firstObject.frame);
    Slic3r::GUI::PrintedMenuBarRect out;
    out.x = int(NSMinX(r));
    out.y = int(top - NSMaxY(r));
    out.w = int(NSWidth(r));
    out.h = int(NSHeight(r));
    g_on_click(out);
}
@end

namespace Slic3r {
namespace GUI {

void printed_menubar_install(const std::string& icon_path, std::function<void(const PrintedMenuBarRect&)> on_click)
{
    g_on_click = std::move(on_click);
    if (g_item != nil)
        return;
    g_item   = [[[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength] retain];
    g_target = [[PrintedMenuBarTarget alloc] init];
    NSImage* image = [[NSImage alloc] initWithContentsOfFile:[NSString stringWithUTF8String:icon_path.c_str()]];
    if (image != nil) {
        // The file is drawn at twice the size; 16 points tall, as wide as the mark is.
        const NSSize px = image.size;
        image.size      = px.height > 0 ? NSMakeSize(16.0 * px.width / px.height, 16.0) : NSMakeSize(21, 16);
        [image setTemplate:YES]; // white on a dark menu bar, black on a light one, like the system's items
        g_item.button.image = image;
        [image release];
    } else
        g_item.button.title = @"P";
    g_item.button.toolTip = @"PRINT3D";
    g_item.button.target  = g_target;
    g_item.button.action  = @selector(clicked:);
    [g_item.button sendActionOn:NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown];
}

void printed_menubar_remove()
{
    if (g_item != nil) {
        [[NSStatusBar systemStatusBar] removeStatusItem:g_item];
        [g_item release];
    }
    [g_target release];
    g_item   = nil;
    g_target = nil;
    g_on_click = nullptr;
}

void printed_menubar_highlight(bool on)
{
    if (g_item != nil)
        [g_item.button highlight:on];
}

void printed_menubar_style_panel(void* native_view, double corner_radius)
{
    NSView* view = (NSView*) native_view;
    NSWindow* win = view.window;
    if (win == nil)
        return;
    win.opaque            = NO;
    win.backgroundColor   = [NSColor clearColor];
    win.hasShadow         = YES;
    win.level             = NSPopUpMenuWindowLevel;
    win.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary |
                             NSWindowCollectionBehaviorTransient;
    NSView* content = win.contentView;
    content.wantsLayer             = YES;
    content.layer.cornerRadius     = corner_radius;
    content.layer.masksToBounds    = YES;
    content.layer.backgroundColor  = [NSColor clearColor].CGColor;
    [win invalidateShadow];
}

void printed_menubar_unwatch()
{
    if (g_global_monitor != nil) [NSEvent removeMonitor:g_global_monitor];
    if (g_local_monitor != nil) [NSEvent removeMonitor:g_local_monitor];
    g_global_monitor = nil;
    g_local_monitor  = nil;
}

void printed_menubar_watch_outside(void* native_view, std::function<void()> on_outside)
{
    printed_menubar_unwatch();
    NSWindow* panel = ((NSView*) native_view).window;
    if (panel == nil)
        return;
    // The blocks keep their own copy of the callback; it runs on the main thread, after this event.
    auto* cb = new std::function<void()>(std::move(on_outside));
    const NSEventMask mask = NSEventMaskLeftMouseDown | NSEventMaskRightMouseDown | NSEventMaskOtherMouseDown;
    g_global_monitor = [[NSEvent addGlobalMonitorForEventsMatchingMask:mask handler:^(NSEvent*) {
        dispatch_async(dispatch_get_main_queue(), ^{ (*cb)(); });
    }] retain];
    g_local_monitor = [[NSEvent addLocalMonitorForEventsMatchingMask:mask handler:^NSEvent*(NSEvent* e) {
        NSWindow* mark = g_item != nil ? g_item.button.window : nil;
        if (e.window != panel && e.window != mark)
            dispatch_async(dispatch_get_main_queue(), ^{ (*cb)(); });
        return e;
    }] retain];
    // The callback outlives the monitors only by the time its queued calls take; it is small, and kept.
}

void printed_menubar_show_panel(void* native_view)
{
    NSWindow* win = ((NSView*) native_view).window;
    if (win != nil)
        [win orderFrontRegardless];
}

} // namespace GUI
} // namespace Slic3r
