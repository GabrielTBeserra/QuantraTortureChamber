#ifdef __APPLE__

#import <Cocoa/Cocoa.h>
#include "cocoa_window.h"
#include <quantra/logger.hpp>

// ObjC target that forwards menu clicks to the C++ callback.
// representedObject carries the item's string id.
@interface QuantraMenuTarget : NSObject
@property (nonatomic, assign) std::function<void(const std::string&)>* callback;
@property (nonatomic, assign) std::function<void(const std::string&)>* trayCallback;
- (void)menuClicked:(NSMenuItem*)sender;
- (void)trayClicked:(NSMenuItem*)sender;
@end

@implementation QuantraMenuTarget
- (void)menuClicked:(NSMenuItem*)sender {
    if (self.callback && sender.representedObject) {
        (*self.callback)([sender.representedObject UTF8String]);
    }
}
- (void)trayClicked:(NSMenuItem*)sender {
    if (self.trayCallback && sender.representedObject) {
        (*self.trayCallback)([sender.representedObject UTF8String]);
    }
}
@end

namespace quantra {

// Shared target — callbacks are rebound per window; last writer wins.
// (Single-window is the common case; multi-window menus need a fuller design.)
static QuantraMenuTarget* g_menu_target = nil;
static QuantraMenuTarget* menu_target() {
    if (!g_menu_target) g_menu_target = [[QuantraMenuTarget alloc] init];
    return g_menu_target;
}

CocoaWindowImpl::CocoaWindowImpl(const WindowOptions& options, const std::string& preload_script) {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];

    NSRect frame = NSMakeRect(0, 0, options.width, options.height);
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable;
    if (options.resizable) {
        style |= NSWindowStyleMaskResizable;
    }

    NSWindow* window = [[NSWindow alloc] initWithContentRect:frame
                                                   styleMask:style
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
    [window center];
    [window setTitle:[NSString stringWithUTF8String:options.title.c_str()]];

    ns_window_ = (__bridge_retained void*)window;
    webview_ = std::make_shared<WKWebViewImpl>(ns_window_);
    webview_->initialize(options, preload_script);

    if (!options.dev_url.empty()) {
        webview_->navigate(options.dev_url);
    } else if (!options.url.empty()) {
        webview_->navigate(options.url);
    } else if (!options.dist_path.empty()) {
        webview_->navigate("app://" + options.custom_scheme_host + "/index.html");
    }

    [window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];

    [[NSNotificationCenter defaultCenter] addObserverForName:NSWindowWillCloseNotification
                                                      object:window
                                                       queue:[NSOperationQueue mainQueue]
                                                  usingBlock:^(NSNotification*) {
        is_closed_ = true;
        emit_window_event("closed");
        invoke_on_closed();
        if ([NSApp windows].count <= 1) {
            [NSApp terminate:nil];
        }
    }];

    [[NSNotificationCenter defaultCenter] addObserverForName:NSWindowDidResizeNotification
                                                      object:window
                                                       queue:[NSOperationQueue mainQueue]
                                                  usingBlock:^(NSNotification*) {
        NSRect f = [window frame];
        emit_window_event("resize", {{"width", f.size.width}, {"height", f.size.height}});
    }];

    [[NSNotificationCenter defaultCenter] addObserverForName:NSWindowDidMoveNotification
                                                      object:window
                                                       queue:[NSOperationQueue mainQueue]
                                                  usingBlock:^(NSNotification*) {
        NSRect f = [window frame];
        emit_window_event("move", {{"x", f.origin.x}, {"y", f.origin.y}});
    }];

    [[NSNotificationCenter defaultCenter] addObserverForName:NSWindowDidBecomeKeyNotification
                                                      object:window
                                                       queue:[NSOperationQueue mainQueue]
                                                  usingBlock:^(NSNotification*) {
        emit_window_event("focus");
    }];

    [[NSNotificationCenter defaultCenter] addObserverForName:NSWindowDidResignKeyNotification
                                                      object:window
                                                       queue:[NSOperationQueue mainQueue]
                                                  usingBlock:^(NSNotification*) {
        emit_window_event("blur");
    }];
}

CocoaWindowImpl::~CocoaWindowImpl() {
    if (ns_window_) {
        NSWindow* win = (__bridge_transfer NSWindow*)ns_window_;
        [win close];
        ns_window_ = nullptr;
    }
}

void CocoaWindowImpl::show() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    [win makeKeyAndOrderFront:nil];
}

void CocoaWindowImpl::hide() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    [win orderOut:nil];
}

void CocoaWindowImpl::close() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    [win performClose:nil];
}

void CocoaWindowImpl::set_title(const std::string& title) {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    [win setTitle:[NSString stringWithUTF8String:title.c_str()]];
}

void CocoaWindowImpl::set_size(int width, int height) {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    NSSize size = NSMakeSize(width, height);
    [win setContentSize:size];
}

void CocoaWindowImpl::set_fullscreen(bool fullscreen) {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    // toggleFullScreen flips state — check the current state first so
    // set_fullscreen(true) called twice doesn't turn it back off.
    bool is_full = (win.styleMask & NSWindowStyleMaskFullScreen) != 0;
    if (is_full != fullscreen) {
        [win toggleFullScreen:nil];
    }
}

void CocoaWindowImpl::minimize() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    [win miniaturize:nil];
}

void CocoaWindowImpl::maximize() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    [win zoom:nil];
}

void CocoaWindowImpl::focus() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    [win deminiaturize:nil];
    [win makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
}

void CocoaWindowImpl::center() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    [win center];
}

bool CocoaWindowImpl::is_maximized() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    return [win isZoomed];
}

bool CocoaWindowImpl::is_minimized() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    return [win isMiniaturized];
}

// Content rect, not the outer frame — consistent with the Win32 client rect.
json CocoaWindowImpl::get_position() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    NSRect f = [win contentRectForFrameRect:[win frame]];
    return {{"x", f.origin.x}, {"y", f.origin.y}};
}

json CocoaWindowImpl::get_size() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    NSRect f = [win contentRectForFrameRect:[win frame]];
    return {{"width", f.size.width}, {"height", f.size.height}};
}

void CocoaWindowImpl::set_position(int x, int y) {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    NSRect frame = [win frame];
    // macOS origin is bottom-left; keep the window's current size.
    [win setFrameOrigin:NSMakePoint(x, y - frame.size.height)];
}

void CocoaWindowImpl::set_always_on_top(bool flag) {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    [win setLevel:flag ? NSFloatingWindowLevel : NSNormalWindowLevel];
}

void CocoaWindowImpl::set_resizable(bool flag) {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    NSWindowStyleMask mask = win.styleMask;
    if (flag) mask |= NSWindowStyleMaskResizable;
    else mask &= ~NSWindowStyleMaskResizable;
    win.styleMask = mask;
}

void CocoaWindowImpl::start_drag() {
    NSWindow* win = (__bridge NSWindow*)ns_window_;
    NSEvent* ev = [NSApp currentEvent];
    if (ev) [win performWindowDragWithEvent:ev];
}

bool CocoaWindowImpl::is_closed() const {
    return is_closed_;
}

void* CocoaWindowImpl::get_native_handle() {
    return ns_window_;
}

std::shared_ptr<IWebView> CocoaWindowImpl::get_webview() {
    return webview_;
}

// ---------- tray / menus (real Cocoa implementations) ----------

void CocoaWindowImpl::set_tray(const std::string&, const std::string& tooltip) {
    NSStatusItem* item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
    item.button.title = [NSString stringWithUTF8String:tooltip.empty() ? "App" : tooltip.c_str()];
    status_item_ = (__bridge_retained void*)item;
}

void CocoaWindowImpl::remove_tray() {
    if (status_item_) {
        NSStatusItem* item = (__bridge_transfer NSStatusItem*)status_item_;
        [[NSStatusBar systemStatusBar] removeStatusItem:item];
        status_item_ = nullptr;
    }
}

void CocoaWindowImpl::notify(const std::string& title, const std::string& body) {
    // UNUserNotificationCenter is the modern API; fall back to NSLog so the
    // call is never silently dropped.
    NSString* t = [NSString stringWithUTF8String:title.c_str()];
    NSString* b = [NSString stringWithUTF8String:body.c_str()];
    if ([NSUserNotificationCenter class]) {
        NSUserNotification* n = [[NSUserNotification alloc] init];
        n.title = t; n.informativeText = b;
        [[NSUserNotificationCenter defaultUserNotificationCenter] deliverNotification:n];
    } else {
        NSLog(@"[Quantra] %@ — %@", t, b);
    }
}

void CocoaWindowImpl::set_tray_menu(const json& items) {
    if (items.is_array()) tray_menu_items_ = items;
    if (!status_item_ || !tray_menu_items_.is_array()) return;
    NSStatusItem* item = (__bridge NSStatusItem*)status_item_;
    QuantraMenuTarget* target = menu_target();
    // Tray clicks re-emit as the "tray:menu" window event.
    static std::function<void(const std::string&)> tray_fwd = [this](const std::string& id) {
        emit_window_event("tray:menu", {{"id", id}});
    };
    target.trayCallback = &tray_fwd;
    NSMenu* menu = [[NSMenu alloc] init];
    for (const auto& it : tray_menu_items_) {
        if (it.value("type", "") == "separator") {
            [menu addItem:[NSMenuItem separatorItem]];
            continue;
        }
        std::string label = it.value("label", it.value("id", ""));
        std::string id = it.value("id", label);
        NSMenuItem* mi = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:label.c_str()]
                                                  action:@selector(trayClicked:)
                                           keyEquivalent:@""];
        mi.enabled = it.value("enabled", true);
        mi.target = target;
        mi.representedObject = [NSString stringWithUTF8String:id.c_str()];
        [menu addItem:mi];
    }
    item.menu = menu;
}

void CocoaWindowImpl::set_menu(const json& menu) {
    if (!menu.is_array()) return;
    QuantraMenuTarget* target = menu_target();
    target.callback = &menu_event_cb_;
    NSMenu* bar = [NSApp mainMenu] ?: [[NSMenu alloc] init];
    for (const auto& top : menu) {
        NSString* label = [NSString stringWithUTF8String:top.value("label", "Menu").c_str()];
        NSMenuItem* topItem = [[NSMenuItem alloc] initWithTitle:label action:nil keyEquivalent:@""];
        NSMenu* sub = [[NSMenu alloc] initWithTitle:label];
        for (const auto& it : top.value("submenu", json::array())) {
            if (it.value("type", "") == "separator") {
                [sub addItem:[NSMenuItem separatorItem]];
                continue;
            }
            std::string lbl = it.value("label", it.value("id", ""));
            std::string id = it.value("id", lbl);
            std::string accel = it.value("accelerator", "");
            // Map "Ctrl+X"/"Cmd+X"/"Alt+X" → macOS keyEquivalent + modifier mask.
            NSString* key = @"";
            NSEventModifierFlags mask = NSEventModifierFlagCommand;
            if (!accel.empty()) {
                auto plus = accel.find_last_of('+');
                std::string k = plus == std::string::npos ? accel : accel.substr(plus + 1);
                if (k.size() == 1) key = [NSString stringWithUTF8String:k.c_str()].lowercaseString;
                if (accel.find("Shift") != std::string::npos) mask |= NSEventModifierFlagShift;
                if (accel.find("Alt") != std::string::npos) mask |= NSEventModifierFlagOption;
                if (accel.find("Ctrl") != std::string::npos) mask |= NSEventModifierFlagControl;
            }
            NSMenuItem* mi = [[NSMenuItem alloc] initWithTitle:[NSString stringWithUTF8String:lbl.c_str()]
                                                      action:@selector(menuClicked:)
                                               keyEquivalent:key];
            mi.enabled = it.value("enabled", true);
            mi.target = target;
            mi.representedObject = [NSString stringWithUTF8String:id.c_str()];
            mi.keyEquivalentModifierMask = mask;
            [sub addItem:mi];
        }
        topItem.submenu = sub;
        [bar addItem:topItem];
    }
    [NSApp setMainMenu:bar];
}

void CocoaWindowImpl::set_menu_event_callback(std::function<void(const std::string&)> cb) {
    menu_event_cb_ = std::move(cb);
}

} // namespace quantra

#endif // __APPLE__
