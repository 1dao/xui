#import "appkit.h"
#include "lua_xui_host.h"

#include <stdio.h>
#include <string.h>

@interface XUILuaWindow : NSObject <NSWindowDelegate, MTKViewDelegate>
@property(nonatomic, strong) NSWindow *window;
@property(nonatomic, strong) XUIAppKitMetalView *canvas;
@property(nonatomic, strong) id<MTLCommandQueue> queue;
@property(nonatomic, assign) xui_metal_renderer *renderer;
@property(nonatomic, assign) BOOL closed;
@end

@implementation XUILuaWindow

- (void)dealloc
{
    _canvas.ui = NULL;
    xui_metal_destroy(_renderer);
}

- (void)windowWillClose:(NSNotification *)notification
{
    (void)notification;
    self.closed = YES;
}

- (void)resizeContent
{
    const NSSize size = self.canvas.bounds.size;
    xui_resize(self.canvas.ui, size.width, size.height);
    for (NSView *view in self.canvas.subviews) {
        if ([view isKindOfClass:NSTextField.class])
            xui_appkit_sync_slot(view, self.canvas.ui, (xui_widget_id)view.tag);
    }
}

- (void)mtkView:(MTKView *)view drawableSizeWillChange:(CGSize)size
{
    (void)view;
    (void)size;
    [self resizeContent];
}

- (void)drawInMTKView:(MTKView *)view
{
    if (!self.closed)
        xui_appkit_draw_metal_frame(view, self.queue, self.renderer, self.canvas.ui, NO);
}

- (void)windowDidResize:(NSNotification *)notification
{
    (void)notification;
    [self resizeContent];
}

@end

static XUILuaWindow *native_window(const xui_lua_host *host)
{
    return (__bridge XUILuaWindow *)host;
}

xui_lua_host *xui_lua_host_create(xui_ui *ui, int width, int height, const char *title)
{
    if (!NSThread.isMainThread) return NULL;
    @autoreleasepool {
        NSString *caption = [NSString stringWithUTF8String:title];
        if (!caption) return NULL;
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        if (!device) return NULL;

        NSApplication *app = NSApplication.sharedApplication;
        static BOOL launched;
        if (!launched) {
            [app setActivationPolicy:NSApplicationActivationPolicyRegular];
            [app finishLaunching];
            launched = YES;
        }

        XUILuaWindow *host = [[XUILuaWindow alloc] init];
        host.queue = [device newCommandQueue];
        host.renderer = xui_metal_create((__bridge void *)device);
        if (!host.queue || !host.renderer) return NULL;

        const NSRect bounds = NSMakeRect(0, 0, width, height);
        host.window = [[NSWindow alloc] initWithContentRect:bounds
            styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
            backing:NSBackingStoreBuffered defer:NO];
        host.canvas = [[XUIAppKitMetalView alloc] initWithFrame:bounds device:device];
        if (!host.window || !host.canvas) return NULL;
        host.window.releasedWhenClosed = NO;
        host.window.title = caption;
        host.window.delegate = host;
        host.window.acceptsMouseMovedEvents = YES;
        host.canvas.ui = ui;
        host.canvas.colorPixelFormat = MTLPixelFormatBGRA8Unorm;
        host.canvas.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
        host.canvas.paused = YES;
        host.canvas.enableSetNeedsDisplay = YES;
        host.canvas.delegate = host;
        host.window.contentView = host.canvas;
        [host resizeContent];
        [host.window center];
        [host.window makeKeyAndOrderFront:nil];
        [app activateIgnoringOtherApps:YES];
        return (xui_lua_host *)(__bridge_retained void *)host;
    }
}

void xui_lua_host_destroy(xui_lua_host *host)
{
    if (!host) return;
    @autoreleasepool {
        XUILuaWindow *window = (__bridge_transfer XUILuaWindow *)(void *)host;
        window.canvas.delegate = nil;
        window.canvas.ui = NULL;
        window.window.delegate = nil;
        if (!window.closed) [window.window close];
    }
}

bool xui_lua_host_closed(const xui_lua_host *host)
{
    return !host || native_window(host).closed;
}

bool xui_lua_host_step(xui_lua_host *host, char *error, size_t capacity)
{
    if (!NSThread.isMainThread) {
        snprintf(error, capacity, "xui must run on the AppKit main thread");
        return false;
    }
    if (xui_lua_host_closed(host)) return true;
    @autoreleasepool {
        NSApplication *app = NSApp;
        for (unsigned i = 0; i < 256; ++i) {
            NSEvent *event = [app nextEventMatchingMask:NSEventMaskAny untilDate:NSDate.distantPast
                inMode:NSDefaultRunLoopMode dequeue:YES];
            if (!event) break;
            [app sendEvent:event];
        }
        [app updateWindows];
        if (!xui_lua_host_closed(host)) [native_window(host).window displayIfNeeded];
    }
    return true;
}

void xui_lua_host_redraw(xui_lua_host *host)
{
    [native_window(host).canvas setNeedsDisplay:YES];
}

bool xui_lua_host_attach_edit(xui_lua_host *host, xui_widget_id slot, const char *text)
{
    @autoreleasepool {
        XUILuaWindow *window = native_window(host);
        if ([window.canvas viewWithTag:(NSInteger)slot]) return false;
        NSString *value = [NSString stringWithUTF8String:text];
        if (!value) return false;
        NSTextField *edit = [NSTextField textFieldWithString:value];
        edit.tag = (NSInteger)slot;
        edit.usesSingleLineMode = YES;
        [window.canvas addSubview:edit];
        xui_appkit_sync_slot(edit, window.canvas.ui, slot);
        return true;
    }
}

char *xui_lua_host_get_edit_text(xui_lua_host *host, xui_widget_id slot)
{
    @autoreleasepool {
        NSTextField *edit = (NSTextField *)[native_window(host).canvas viewWithTag:(NSInteger)slot];
        if (!edit) return NULL;
        NSString *value = edit.currentEditor.string ?: edit.stringValue;
        const char *text = value.UTF8String;
        return text ? strdup(text) : NULL;
    }
}

bool xui_lua_host_set_edit_text(xui_lua_host *host, xui_widget_id slot, const char *text)
{
    @autoreleasepool {
        NSTextField *edit = (NSTextField *)[native_window(host).canvas viewWithTag:(NSInteger)slot];
        NSString *value = [NSString stringWithUTF8String:text];
        if (!edit || !value) return false;
        edit.stringValue = value;
        edit.currentEditor.string = value;
        return true;
    }
}
