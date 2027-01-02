#import "appkit.h"
#import <QuartzCore/QuartzCore.h>
#include "xui_host.h"
#include "image.h"
#include "ui.inl"
#include "utils.h"

#include <stdio.h>
#include <string.h>

static xui_appkit_menu_style menu_palette(const xui_ui *ui)
{
    const widget *root = &ui->widgets[XUI_ROOT];
    return (xui_appkit_menu_style){_xui_native_background(ui, root->native_background),
        root->native_text.a ? root->native_text : ui->theme.tree.text,
        _xui_control_outline(&ui->theme), ui->theme.tree.hover, ui->theme.tree.selected};
}

@interface XUIWindowTextArea : NSScrollView
@property(nonatomic, assign) NSInteger tag;
@property(nonatomic, assign) BOOL readOnly;
@property(nonatomic, assign) BOOL inputDisabled;
@end

@implementation XUIWindowTextArea
@synthesize tag = _tag;

- (NSView *)hitTest:(NSPoint)point
{
    return self.inputDisabled ? nil : [super hitTest:point];
}
@end

@interface XUIWindowSplitterView : XUIAppKitSplitterView
@property(nonatomic, assign) NSInteger tag;
@end

@implementation XUIWindowSplitterView
@synthesize tag = _tag;
@end

@interface XUIWindowCanvas : XUIAppKitMetalView
@property(nonatomic, assign) xui_widget_id titleDrag;
@property(nonatomic, assign) xui_window_context_menu contextMenuEvent;
@property(nonatomic, assign) void *contextMenuContext;
@property(nonatomic, assign) xui_window_file_drag fileDrag;
@property(nonatomic, assign) xui_window_file_drop fileDrop;
@end

@implementation XUIWindowCanvas
- (BOOL)acceptsFirstResponder { return YES; }

- (void)mouseDown:(NSEvent *)event
{
    xui_rect drag;
    if (self.titleDrag && xui_get_visible_bounds(self.ui, self.titleDrag, &drag)) {
        const xui_point p = [self xuiPositionForEvent:event];
        if (NSPointInRect(NSMakePoint(p.x, p.y), NSMakeRect(drag.x, drag.y, drag.width, drag.height))) {
            if (event.clickCount == 2) [self.window zoom:nil];
            else [self.window performWindowDragWithEvent:event];
            return;
        }
    }
    [self.window makeFirstResponder:self];
    [super mouseDown:event];
}

- (NSMenu *)menuForEvent:(NSEvent *)event
{
    if (self.contextMenuEvent)
        self.contextMenuEvent(self.contextMenuContext, [self xuiPositionForEvent:event]);
    return nil;
}

- (xui_point)fileDropPoint:(id<NSDraggingInfo>)sender
{
    const NSPoint point = [self convertPoint:sender.draggingLocation fromView:nil];
    const NSPoint origin = self.bounds.origin;
    return (xui_point){point.x - origin.x, point.y - origin.y};
}

- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender
{
    const BOOL files = [sender.draggingPasteboard canReadObjectForClasses:@[NSURL.class]
        options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
    return self.fileDrag && self.fileDrag(self.contextMenuContext, [self fileDropPoint:sender],
        files && (sender.draggingSourceOperationMask & NSDragOperationCopy)) ? NSDragOperationCopy : NSDragOperationNone;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender
{
    return [self draggingUpdated:sender];
}

- (void)draggingExited:(id<NSDraggingInfo>)sender
{
    (void)sender;
    if (self.fileDrag) self.fileDrag(self.contextMenuContext, (xui_point){0}, false);
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender
{
    BOOL delivered = NO;
    if (self.fileDrop && [self draggingUpdated:sender] == NSDragOperationCopy) {
        NSArray<NSURL *> *urls = [sender.draggingPasteboard readObjectsForClasses:@[NSURL.class]
            options:@{NSPasteboardURLReadingFileURLsOnlyKey: @YES}];
        const xui_point point = [self fileDropPoint:sender];
        for (NSUInteger i = 0; i < urls.count && i < 64; ++i) {
            const char *path = urls[i].path.UTF8String;
            if (!path || !*path) continue;
            self.fileDrop(self.contextMenuContext, point, path);
            delivered = YES;
        }
    }
    [self draggingExited:sender];
    return delivered;
}
@end

@interface XUIWindowHost : NSObject <NSWindowDelegate, MTKViewDelegate, NSTextFieldDelegate, NSTextViewDelegate>
@property(nonatomic, strong) NSWindow *window;
@property(nonatomic, assign) NSRect normalFrame;
@property(nonatomic, strong) XUIWindowCanvas *canvas;
@property(nonatomic, strong) id<MTLCommandQueue> queue;
@property(nonatomic, assign) xui_metal_renderer *renderer;
@property(nonatomic, assign) BOOL closed;
@property(nonatomic, assign) BOOL deferClose;
@property(nonatomic, assign) BOOL closeRequested;
@property(nonatomic, assign) xui_window_control_event controlEvent;
@property(nonatomic, assign) xui_window_shortcut_event shortcutEvent;
@property(nonatomic, assign) xui_window_layout_update layoutUpdate;
@property(nonatomic, assign) void *controlContext;
@property(nonatomic, assign) NSInteger popupSelection;
- (void)syncControls;
- (void)choiceChanged:(NSControl *)control;
- (void)menuChoiceChanged:(NSMenuItem *)item;
- (void)popupItemChosen:(NSMenuItem *)item;
@end

@implementation XUIWindowHost

- (void)dealloc
{
    _canvas.ui = NULL;
    xui_metal_destroy(_renderer);
}

- (BOOL)windowShouldClose:(NSWindow *)sender
{
    (void)sender;
    if (!self.deferClose) return YES;
    self.closeRequested = YES;
    return NO;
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
    self.layoutUpdate(self.controlContext);
    [self syncControls];
}

- (void)syncControls
{
    for (NSView *view in self.canvas.subviews) {
        if ([view isKindOfClass:XUIWindowSplitterView.class]) {
            const xui_widget_id divider = (xui_widget_id)view.tag;
            xui_appkit_sync_slot(view, self.canvas.ui, divider);
            if (!xui_is_enabled(self.canvas.ui, divider)) view.hidden = YES;
            continue;
        }
        if (![view isKindOfClass:NSControl.class] && ![view isKindOfClass:XUIWindowTextArea.class]) continue;
        const xui_widget_id slot = (xui_widget_id)view.tag;
        const BOOL enabled = xui_is_enabled(self.canvas.ui, slot);
        if ([view isKindOfClass:NSTextField.class]) {
            NSTextField *edit = (NSTextField *)view;
            if (!enabled && edit.currentEditor) [self.window makeFirstResponder:nil];
            edit.enabled = enabled;
        } else if ([view isKindOfClass:XUIWindowTextArea.class]) {
            XUIWindowTextArea *area = (XUIWindowTextArea *)view;
            NSTextView *edit = (NSTextView *)area.documentView;
            if (!enabled && self.window.firstResponder == edit) [self.window makeFirstResponder:nil];
            area.inputDisabled = !enabled;
            edit.editable = enabled && !area.readOnly;
            edit.selectable = enabled;
        } else {
            if (!enabled && self.window.firstResponder == view) [self.window makeFirstResponder:nil];
            ((NSControl *)view).enabled = enabled;
        }
        xui_appkit_sync_slot(view, self.canvas.ui, slot);
        if (view.hidden) {
            NSResponder *responder = self.window.firstResponder;
            if (([view isKindOfClass:NSTextField.class] && ((NSTextField *)view).currentEditor == responder) ||
                ([responder isKindOfClass:NSView.class] && [(NSView *)responder isDescendantOf:view]))
                [self.window makeFirstResponder:nil];
        }
    }
}

- (void)choiceChanged:(NSControl *)control
{
    if (control.enabled) self.controlEvent(self.controlContext, (xui_widget_id)control.tag, false);
}

- (void)menuChoiceChanged:(NSMenuItem *)item
{
    NSPopUpButton *popup = (NSPopUpButton *)[self.canvas viewWithTag:item.tag];
    if (!popup.enabled) return;
    [popup selectItem:item];
    [self choiceChanged:popup];
}

- (void)popupItemChosen:(NSMenuItem *)item
{
    self.popupSelection = item.tag;
}

- (void)controlTextDidChange:(NSNotification *)notification
{
    NSTextField *edit = notification.object;
    NSTextView *editor = (NSTextView *)edit.currentEditor;
    if (edit.enabled && !editor.hasMarkedText)
        self.controlEvent(self.controlContext, (xui_widget_id)edit.tag, false);
}

- (BOOL)control:(NSControl *)control textView:(NSTextView *)editor doCommandBySelector:(SEL)command
{
    if (command != @selector(insertNewline:) || editor.hasMarkedText || !control.enabled) return NO;
    NSEvent *event = NSApp.currentEvent;
    if (event.modifierFlags & (NSEventModifierFlagShift | NSEventModifierFlagControl |
        NSEventModifierFlagOption | NSEventModifierFlagCommand)) return NO;
    if (!(event.type == NSEventTypeKeyDown && event.isARepeat))
        self.controlEvent(self.controlContext, (xui_widget_id)control.tag, true);
    return YES;
}

- (void)textDidChange:(NSNotification *)notification
{
    NSTextView *editor = notification.object;
    XUIWindowTextArea *area = (XUIWindowTextArea *)editor.enclosingScrollView;
    if (area && editor.editable && !editor.hasMarkedText)
        self.controlEvent(self.controlContext, (xui_widget_id)area.tag, false);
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

- (BOOL)windowShouldZoom:(NSWindow *)sender toFrame:(NSRect)frame
{
    (void)frame;
    if (!sender.isZoomed) self.normalFrame = sender.frame;
    return YES;
}

- (void)windowDidResize:(NSNotification *)notification
{
    (void)notification;
    [self resizeContent];
}

@end

static XUIWindowHost *native_window(const xui_window_host *host)
{
    return (__bridge XUIWindowHost *)host;
}

bool xui_window_get_placement(xui_window *window, xui_window_placement *out)
{
    XUIWindowHost *owner = native_window(_xui_window_get_host(window));
    NSWindow *w = owner.window;
    if (!w || !out || (w.styleMask & NSWindowStyleMaskFullScreen)) return false;
    NSRect r = w.isZoomed && !NSIsEmptyRect(owner.normalFrame) ? owner.normalFrame : w.frame;
    *out = (xui_window_placement){(int)r.origin.x, (int)r.origin.y, (int)r.size.width,
        (int)r.size.height, w.isZoomed != NO};
    return true;
}

bool xui_window_set_placement(xui_window *window, const xui_window_placement *frame)
{
    NSWindow *w = (__bridge NSWindow *)xui_window_native_handle(window);
    if (!w || !frame || frame->width <= 0 || frame->height <= 0 ||
        (w.styleMask & NSWindowStyleMaskFullScreen)) return false;
    NSRect r = NSMakeRect(frame->x, frame->y, frame->width, frame->height);
    NSScreen *screen = NSScreen.mainScreen;
    for (NSScreen *candidate in NSScreen.screens)
        if (NSPointInRect(NSMakePoint(NSMidX(r), NSMidY(r)), candidate.frame)) { screen = candidate; break; }
    if (!screen) return false;
    NSRect area = screen.visibleFrame;
    r.size.width = MIN(r.size.width, area.size.width);
    r.size.height = MIN(r.size.height, area.size.height);
    r.origin.x = MAX(NSMinX(area), MIN(r.origin.x, NSMaxX(area) - r.size.width));
    r.origin.y = MAX(NSMinY(area), MIN(r.origin.y, NSMaxY(area) - r.size.height));
    if (w.isZoomed) [w zoom:nil];
    [w setFrame:r display:YES];
    if (frame->maximized && !w.isZoomed) [w zoom:nil];
    return true;
}

static void minimize_window(void *context) { [native_window(context).window miniaturize:nil]; }
static void zoom_window(void *context) { [native_window(context).window zoom:nil]; }
static void close_window(void *context) { [native_window(context).window performClose:nil]; }

bool _xui_window_host_set_title_bar(xui_window_host *host, const xui_window_title_bar *bar)
{
    XUIWindowHost *owner = native_window(host);
    if (owner.canvas.titleDrag) return false;
    owner.canvas.titleDrag = bar->drag;
    NSWindow *window = owner.window;
    window.titleVisibility = NSWindowTitleHidden;
    window.titlebarAppearsTransparent = YES;
    window.styleMask |= NSWindowStyleMaskFullSizeContentView;
    [window standardWindowButton:NSWindowCloseButton].hidden = YES;
    [window standardWindowButton:NSWindowMiniaturizeButton].hidden = YES;
    [window standardWindowButton:NSWindowZoomButton].hidden = YES;
    xui_set_button_callback(owner.canvas.ui, bar->minimize, minimize_window, host);
    xui_set_button_callback(owner.canvas.ui, bar->maximize, zoom_window, host);
    xui_set_button_callback(owner.canvas.ui, bar->close, close_window, host);
    [owner resizeContent];
    return true;
}

void xui_window_destroy_texture(xui_texture texture) { xui_metal_destroy_texture(texture); }

xui_texture xui_window_create_texture(xui_window *window, const void *pixels, size_t length,
    uint32_t width, uint32_t height, uint32_t pitch)
{
    NSWindow *native = (__bridge NSWindow *)xui_window_native_handle(window);
    XUIWindowHost *host = (XUIWindowHost *)native.delegate;
    return xui_metal_create_texture(host.renderer, pixels, length, width, height, pitch);
}

void *_xui_host_native(xui_window_host *host, xui_widget_id id)
{
    XUIWindowHost *window = native_window(host);
    if (id == XUI_ROOT) return (__bridge void *)window.window;
    return (__bridge void *)[window.canvas viewWithTag:(NSInteger)id];
}

bool _xui_host_limits(xui_window_host *host, int w, int h, int mw, int mh)
{
    NSWindow *window = native_window(host).window;
    window.contentMaxSize = NSMakeSize(mw ? mw : CGFLOAT_MAX, mh ? mh : CGFLOAT_MAX);
    window.contentMinSize = NSMakeSize(w, h);
    return true;
}

bool _xui_host_icon(xui_window_host *host, void *icon)
{
    NSButton *button = [native_window(host).window standardWindowButton:NSWindowDocumentIconButton];
    button.image = (__bridge NSImage *)icon;
    return button != nil;
}

bool _xui_host_font(xui_window_host *host, xui_widget_id id, const char *family, float size)
{
    NSView *view = [native_window(host).canvas viewWithTag:(NSInteger)id];
    NSFont *font = family && *family ? [NSFont fontWithName:[NSString stringWithUTF8String:family] size:size]
                                     : [NSFont systemFontOfSize:size];
    if (!font) return false;
    if ([view isKindOfClass:XUIWindowTextArea.class]) view = ((NSScrollView *)view).documentView;
    if ([view isKindOfClass:NSTextView.class]) ((NSTextView *)view).font = font;
    else if ([view isKindOfClass:NSControl.class]) ((NSControl *)view).font = font;
    else return false;
    return true;
}

static bool apply_checkbox_colors(xui_window_host *host, xui_widget_id id, xui_color bg, xui_color text)
{
    NSButton *button = (NSButton *)[native_window(host).canvas viewWithTag:(NSInteger)id];
    if (![button isKindOfClass:NSButton.class]) return false;
    button.wantsLayer = YES;
    button.layer.backgroundColor = [NSColor colorWithSRGBRed:bg.r/255.0 green:bg.g/255.0 blue:bg.b/255.0 alpha:bg.a/255.0].CGColor;
    NSColor *ink = text.a ? [NSColor colorWithSRGBRed:text.r/255.0 green:text.g/255.0 blue:text.b/255.0 alpha:text.a/255.0] : NSColor.labelColor;
    button.attributedTitle = [[NSAttributedString alloc] initWithString:button.title
        attributes:@{NSForegroundColorAttributeName:ink, NSFontAttributeName:button.font ?: [NSFont systemFontOfSize:0]}];
    return true;
}

bool _xui_host_checkbox_colors(xui_window_host *host, xui_widget_id id, xui_color bg, xui_color text)
{
    widget *item = &native_window(host).canvas.ui->widgets[id];
    item->native_background = bg;
    item->native_text = text;
    return apply_checkbox_colors(host, id, bg, text);
}

bool _xui_window_host_set_file_drop(xui_window_host *host, xui_window_file_drag drag, xui_window_file_drop drop)
{
    XUIWindowCanvas *canvas = native_window(host).canvas;
    canvas.fileDrag = drag;
    canvas.fileDrop = drop;
    if (drag) [canvas registerForDraggedTypes:@[NSPasteboardTypeFileURL]];
    else [canvas unregisterDraggedTypes];
    return true;
}

static xui_widget_id focused_edit(XUIWindowHost *window)
{
    NSResponder *responder = window.window.firstResponder;
    if (![responder isKindOfClass:NSTextView.class]) return XUI_INVALID_WIDGET;
    for (NSView *view in window.canvas.subviews) {
        if ([view isKindOfClass:XUIWindowTextArea.class] && ((XUIWindowTextArea *)view).documentView == responder)
            return (xui_widget_id)view.tag;
        if ([view isKindOfClass:NSTextField.class] && ((NSTextField *)view).currentEditor == responder)
            return (xui_widget_id)view.tag;
    }
    return XUI_INVALID_WIDGET;
}

static xui_key shortcut_key(NSEvent *event)
{
    NSString *characters = nil;
    if (@available(macOS 10.15, *))
        characters = [event charactersByApplyingModifiers:0];
    if (characters.length != 1) characters = event.charactersIgnoringModifiers;
    if (characters.length != 1) return XUI_KEY_UNKNOWN;
    const unichar key = [characters characterAtIndex:0];
    if (key >= 'a' && key <= 'z') return (xui_key)(key - 'a' + XUI_KEY_A);
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return (xui_key)key;
    if (key >= NSF1FunctionKey && key <= NSF12FunctionKey) return (xui_key)(XUI_KEY_F1 + key - NSF1FunctionKey);
    switch (key) {
    case '\t': case NSBackTabCharacter: return XUI_KEY_TAB;
    case '\r': case NSEnterCharacter: return XUI_KEY_ENTER;
    case 27: return XUI_KEY_ESCAPE;
    case ' ': return XUI_KEY_SPACE;
    case NSBackspaceCharacter: case NSDeleteCharacter: return XUI_KEY_BACKSPACE;
    case NSDeleteFunctionKey: return XUI_KEY_DELETE;
    case NSLeftArrowFunctionKey: return XUI_KEY_LEFT;
    case NSRightArrowFunctionKey: return XUI_KEY_RIGHT;
    case NSUpArrowFunctionKey: return XUI_KEY_UP;
    case NSDownArrowFunctionKey: return XUI_KEY_DOWN;
    case NSHomeFunctionKey: return XUI_KEY_HOME;
    case NSEndFunctionKey: return XUI_KEY_END;
    case NSPageUpFunctionKey: return XUI_KEY_PAGE_UP;
    case NSPageDownFunctionKey: return XUI_KEY_PAGE_DOWN;
    case NSInsertFunctionKey: return XUI_KEY_INSERT;
    default: return XUI_KEY_UNKNOWN;
    }
}

static bool dispatch_shortcut(NSEvent *event, NSApplication *app)
{
    if (event.type != NSEventTypeKeyDown || app.modalWindow) return false;
    NSWindow *target = event.window ?: app.keyWindow;
    if (!target.isKeyWindow || ![target.delegate isKindOfClass:XUIWindowHost.class]) return false;
    XUIWindowHost *window = (XUIWindowHost *)target.delegate;
    NSResponder *responder = target.firstResponder;
    if ([responder isKindOfClass:NSTextView.class] && ((NSTextView *)responder).hasMarkedText) return false;
    const xui_key code = shortcut_key(event);
    if (code == XUI_KEY_UNKNOWN) return false;
    const NSEventModifierFlags flags = event.modifierFlags;
    unsigned modifiers = 0;
    if (flags & NSEventModifierFlagShift) modifiers |= XUI_MOD_SHIFT;
    if (flags & NSEventModifierFlagControl) modifiers |= XUI_MOD_CONTROL;
    if (flags & NSEventModifierFlagOption) modifiers |= XUI_MOD_ALT;
    if (flags & NSEventModifierFlagCommand) modifiers |= XUI_MOD_SUPER;
    const xui_input_event key = {.type = XUI_INPUT_KEY_DOWN, .modifiers = modifiers,
        .data.key = {code, event.isARepeat}};
    return window.shortcutEvent(window.controlContext, &key, focused_edit(window));
}

xui_window_host *_xui_window_host_create(xui_ui *ui, int width, int height, const char *title,
    xui_window_control_event control_event, xui_window_shortcut_event shortcut_event,
    xui_window_layout_update layout_update, xui_window_context_menu context_menu, void *context)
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

        XUIWindowHost *host = [[XUIWindowHost alloc] init];
        host.controlEvent = control_event;
        host.shortcutEvent = shortcut_event;
        host.layoutUpdate = layout_update;
        host.controlContext = context;
        host.queue = [device newCommandQueue];
        host.renderer = xui_metal_create((__bridge void *)device);
        if (!host.queue || !host.renderer) return NULL;

        const NSRect bounds = NSMakeRect(0, 0, width, height);
        host.window = [[NSWindow alloc] initWithContentRect:bounds
            styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
            backing:NSBackingStoreBuffered defer:NO];
        host.canvas = [[XUIWindowCanvas alloc] initWithFrame:bounds device:device];
        if (!host.window || !host.canvas) return NULL;
        host.window.releasedWhenClosed = NO;
        host.window.title = caption;
        host.window.delegate = host;
        host.window.acceptsMouseMovedEvents = YES;
        host.canvas.ui = ui;
        __weak XUIWindowHost *weak_host = host;
        host.canvas.onXuiLayoutChanged = ^{ [weak_host syncControls]; };
        host.canvas.contextMenuEvent = context_menu;
        host.canvas.contextMenuContext = context;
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
        return (xui_window_host *)(__bridge_retained void *)host;
    }
}

void _xui_window_host_destroy(xui_window_host *host)
{
    if (!host) return;
    @autoreleasepool {
        XUIWindowHost *window = (__bridge_transfer XUIWindowHost *)(void *)host;
        for (NSView *view in window.canvas.subviews) {
            if (![view isKindOfClass:XUIWindowSplitterView.class]) continue;
            XUIWindowSplitterView *splitter = (XUIWindowSplitterView *)view;
            splitter.splitter = NULL;
            splitter.onDrag = nil;
        }
        window.canvas.delegate = nil;
        window.canvas.onXuiLayoutChanged = nil;
        window.canvas.contextMenuEvent = NULL;
        [window.canvas unregisterDraggedTypes];
        window.canvas.fileDrag = NULL;
        window.canvas.fileDrop = NULL;
        window.canvas.ui = NULL;
        window.window.delegate = nil;
        if (!window.closed) [window.window close];
    }
}

void _xui_window_host_defer_close(xui_window_host *host, bool enabled)
{
    XUIWindowHost *owner = native_window(host);
    owner.deferClose = enabled;
    if (!enabled) owner.closeRequested = NO;
}

bool _xui_window_host_take_close(xui_window_host *host)
{
    XUIWindowHost *owner = native_window(host);
    bool requested = owner.closeRequested;
    owner.closeRequested = NO;
    return requested;
}

bool _xui_window_host_closed(const xui_window_host *host)
{
    return !host || native_window(host).closed;
}

xui_text_layout _xui_window_host_text_layout(xui_window_host *host)
{
    return xui_metal_text_layout(native_window(host).renderer);
}

bool _xui_window_host_step(xui_window_host *host, int wait_ms, char *error, size_t capacity)
{
    if (!NSThread.isMainThread) {
        snprintf(error, capacity, "xui must run on the AppKit main thread");
        return false;
    }
    if (_xui_window_host_closed(host)) return true;
    @autoreleasepool {
        NSApplication *app = NSApp;
        NSDate *deadline = wait_ms > 0 ? [NSDate dateWithTimeIntervalSinceNow:wait_ms / 1000.0] : NSDate.distantPast;
        for (unsigned i = 0; i < 256; ++i) {
            NSEvent *event = [app nextEventMatchingMask:NSEventMaskAny untilDate:deadline
                inMode:NSDefaultRunLoopMode dequeue:YES];
            if (!event) break;
            if (!dispatch_shortcut(event, app)) [app sendEvent:event];
            deadline = NSDate.distantPast;
        }
        [app updateWindows];
        if (!_xui_window_host_closed(host)) [native_window(host).window displayIfNeeded];
    }
    return true;
}

void _xui_window_host_redraw(xui_window_host *host)
{
    [native_window(host).canvas setNeedsDisplay:YES];
}

void _xui_window_host_sync_controls(xui_window_host *host)
{
    [native_window(host) syncControls];
}

bool _xui_window_host_focus_edit(xui_window_host *host, xui_widget_id slot)
{
    XUIWindowHost *window = native_window(host);
    NSView *control = [window.canvas viewWithTag:(NSInteger)slot];
    if (!control || control.isHiddenOrHasHiddenAncestor || !xui_is_enabled(window.canvas.ui, slot)) return false;
    if ([control isKindOfClass:NSTextField.class])
        return [window.window makeFirstResponder:control];
    if ([control isKindOfClass:XUIWindowTextArea.class])
        return [window.window makeFirstResponder:((XUIWindowTextArea *)control).documentView];
    return false;
}

xui_widget_id _xui_window_host_focused_edit(xui_window_host *host)
{
    return focused_edit(native_window(host));
}

void _xui_window_host_focus_canvas(xui_window_host *host)
{
    XUIWindowHost *window = native_window(host);
    if (![window.window makeFirstResponder:window.canvas])
        [window.window makeFirstResponder:nil];
}

bool _xui_window_host_canvas_focused(xui_window_host *host)
{
    XUIWindowHost *window = native_window(host);
    return window.window.firstResponder == window.canvas;
}

bool _xui_window_host_attach_splitter(xui_window_host *host, xui_widget_id divider,
    xui_splitter *state, xui_window_splitter_drag drag, void *context)
{
    XUIWindowHost *window = native_window(host);
    XUIWindowSplitterView *view = [[XUIWindowSplitterView alloc] initWithFrame:NSZeroRect];
    if (!view) return false;
    view.tag = (NSInteger)divider;
    view.splitter = state;
    view.onDrag = ^(xui_point point) { drag(context, point); };
    [window.canvas addSubview:view positioned:NSWindowAbove relativeTo:nil];
    return true;
}

void _xui_window_host_remove_splitter(xui_window_host *host, xui_widget_id divider)
{
    _xui_window_host_remove_control(host, divider);
}

static bool edit_borderless(NSView *control, bool borderless)
{
    NSFocusRingType ring = borderless ? NSFocusRingTypeNone : NSFocusRingTypeDefault;
    if ([control isKindOfClass:XUIWindowTextArea.class]) {
        NSScrollView *scroll = (NSScrollView *)control;
        scroll.borderType = borderless ? NSNoBorder : NSBezelBorder;
        scroll.documentView.focusRingType = ring;
    } else if ([control isKindOfClass:NSTextField.class]) {
        NSTextField *field = (NSTextField *)control;
        field.bezeled = !borderless;
        if (borderless) field.bordered = NO;
    } else return false;
    control.focusRingType = ring;
    return true;
}

bool _xui_window_host_edit_borderless(xui_window_host *host, xui_widget_id slot, bool borderless)
{
    return edit_borderless([native_window(host).canvas viewWithTag:(NSInteger)slot], borderless);
}

bool _xui_window_host_attach_edit(xui_window_host *host, xui_widget_id slot, const char *text, xui_edit_mode mode,
    const xui_edit_options *options)
{
    @autoreleasepool {
        XUIWindowHost *window = native_window(host);
        if ([window.canvas viewWithTag:(NSInteger)slot]) return false;
        NSString *value = [NSString stringWithUTF8String:text];
        if (!value) return false;
        NSString *placeholder = nil;
        if (options && options->placeholder) {
            placeholder = [NSString stringWithUTF8String:options->placeholder];
            if (!placeholder) return false;
        }
        NSView *control;
        if (mode == XUI_EDIT_SINGLE_LINE) {
            NSTextField *edit = [NSTextField textFieldWithString:value];
            edit.placeholderString = placeholder;
            edit.tag = (NSInteger)slot;
            edit.usesSingleLineMode = YES;
            edit.delegate = window;
            control = edit;
        } else {
            XUIWindowTextArea *scroll = [[XUIWindowTextArea alloc] initWithFrame:NSMakeRect(0, 0, 1, 1)];
            scroll.tag = (NSInteger)slot;
            scroll.readOnly = mode == XUI_EDIT_READ_ONLY;
            const xui_edit_scrollbar scrollbar = options ? options->scrollbar : XUI_EDIT_SCROLLBAR_DEFAULT;
            scroll.hasVerticalScroller = scrollbar != XUI_EDIT_SCROLLBAR_HIDDEN;
            scroll.autohidesScrollers = scrollbar == XUI_EDIT_SCROLLBAR_AUTO;
            scroll.borderType = NSBezelBorder;
            XUIAppKitTextView *edit = [[XUIAppKitTextView alloc] initWithFrame:scroll.contentView.bounds];
            edit.richText = NO;
            // Preserve literal file references and source text across focus changes.
            edit.automaticQuoteSubstitutionEnabled = NO;
            edit.automaticDashSubstitutionEnabled = NO;
            edit.automaticTextReplacementEnabled = NO;
            edit.automaticSpellingCorrectionEnabled = NO;
            edit.allowsUndo = mode != XUI_EDIT_READ_ONLY;
            edit.editable = mode != XUI_EDIT_READ_ONLY;
            edit.verticallyResizable = YES;
            edit.autoresizingMask = NSViewWidthSizable;
            edit.textContainer.widthTracksTextView = YES;
            edit.font = [NSFont systemFontOfSize:[NSFont systemFontSize]];
            edit.string = value;
            edit.placeholder = placeholder;
            edit.delegate = window;
            scroll.documentView = edit;
            control = scroll;
        }
        if (options && options->borderless) edit_borderless(control, true);
        [window.canvas addSubview:control];
        [window syncControls];
        return true;
    }
}

static bool apply_edit_colors(xui_window_host *host, xui_widget_id slot, xui_color background, xui_color text)
{
    @autoreleasepool {
        NSView *control = [native_window(host).canvas viewWithTag:(NSInteger)slot];
        NSColor *fill = [NSColor colorWithSRGBRed:background.r / 255.0 green:background.g / 255.0 blue:background.b / 255.0 alpha:1];
        NSColor *foreground = [NSColor colorWithSRGBRed:text.r / 255.0 green:text.g / 255.0 blue:text.b / 255.0 alpha:1];
        if ([control isKindOfClass:XUIWindowTextArea.class]) {
            XUIWindowTextArea *scroll = (XUIWindowTextArea *)control;
            NSTextView *edit = (NSTextView *)scroll.documentView;
            scroll.backgroundColor = fill;
            edit.backgroundColor = fill;
            edit.textColor = foreground;
            edit.insertionPointColor = foreground;
        } else if ([control isKindOfClass:NSTextField.class]) {
            NSTextField *edit = (NSTextField *)control;
            edit.drawsBackground = YES;
            edit.backgroundColor = fill;
            edit.textColor = foreground;
        } else {
            return false;
        }
        return true;
    }
}

bool _xui_window_host_set_edit_colors(xui_window_host *host, xui_widget_id slot, xui_color background, xui_color text)
{
    if (!apply_edit_colors(host, slot, _xui_native_background(native_window(host).canvas.ui, background), text)) return false;
    widget *item = &native_window(host).canvas.ui->widgets[slot];
    item->native_background = background;
    item->native_text = text;
    return true;
}

void _xui_window_host_update_theme(xui_window_host *host)
{
    XUIWindowCanvas *canvas = native_window(host).canvas;
    xui_ui *ui = canvas.ui;
    for (NSView *view in canvas.subviews) {
        xui_widget_id slot = (xui_widget_id)view.tag;
        if (slot >= ui->count) continue;
        const widget *item = &ui->widgets[slot];
        xui_color bg = item->native_background, ink = item->native_text;
        if (!ink.a) ink = ui->theme.tree.text;
        if ([view isKindOfClass:NSPopUpButton.class]) {
            xui_appkit_dropdown_set_style((NSPopUpButton *)view, menu_palette(ui));
        } else if ([view isKindOfClass:NSButton.class] && ![view isKindOfClass:NSPopUpButton.class]) {
            apply_checkbox_colors(host, slot, bg, ink);
        } else if ([view isKindOfClass:NSTextField.class] || [view isKindOfClass:XUIWindowTextArea.class]) {
            apply_edit_colors(host, slot, _xui_native_background(ui, bg), ink);
        }
    }
}

char *_xui_window_host_get_edit_text(xui_window_host *host, xui_widget_id slot)
{
    @autoreleasepool {
        NSView *control = [native_window(host).canvas viewWithTag:(NSInteger)slot];
        NSString *value;
        if ([control isKindOfClass:XUIWindowTextArea.class]) {
            value = ((NSTextView *)((XUIWindowTextArea *)control).documentView).string;
        } else if ([control isKindOfClass:NSTextField.class]) {
            NSTextField *edit = (NSTextField *)control;
            value = edit.currentEditor.string ?: edit.stringValue;
        } else {
            return NULL;
        }
        const char *text = value.UTF8String;
        return text ? strdup(text) : NULL;
    }
}

bool _xui_window_host_set_edit_text(xui_window_host *host, xui_widget_id slot, const char *text)
{
    @autoreleasepool {
        NSView *control = [native_window(host).canvas viewWithTag:(NSInteger)slot];
        NSString *value = [NSString stringWithUTF8String:text];
        if (!control || !value) return false;
        if ([control isKindOfClass:XUIWindowTextArea.class]) {
            NSTextView *edit = (NSTextView *)((XUIWindowTextArea *)control).documentView;
            edit.string = value;
            [edit setNeedsDisplay:YES];
            if (!edit.editable) [edit scrollRangeToVisible:NSMakeRange(value.length, 0)];
        } else if ([control isKindOfClass:NSTextField.class]) {
            if (strpbrk(text, "\r\n")) return false;
            NSTextField *edit = (NSTextField *)control;
            edit.stringValue = value;
            edit.currentEditor.string = value;
        } else {
            return false;
        }
        return true;
    }
}

static NSTextView *slot_text_view(xui_window_host *host, xui_widget_id slot)
{
    NSView *control = [native_window(host).canvas viewWithTag:(NSInteger)slot];
    if ([control isKindOfClass:XUIWindowTextArea.class])
        return (NSTextView *)((XUIWindowTextArea *)control).documentView;
    if ([control isKindOfClass:NSTextField.class]) {
        NSText *editor = ((NSTextField *)control).currentEditor;
        if ([editor isKindOfClass:NSTextView.class]) return (NSTextView *)editor;
    }
    return nil;
}

bool _xui_window_host_set_edit_spans(xui_window_host *host, xui_widget_id slot, const xui_text_color_span *spans, size_t count, bool reload, const xui_text_span *dirty)
{
    (void)reload;
    @autoreleasepool {
        NSTextView *edit = slot_text_view(host, slot);
        if (!edit || edit.hasMarkedText || !edit.layoutManager) return false;
        NSLayoutManager *layout = edit.layoutManager;
        [layout removeTemporaryAttribute:NSForegroundColorAttributeName forCharacterRange:(dirty
            ? NSMakeRange(dirty->start, dirty->end - dirty->start) : NSMakeRange(0, edit.string.length))];
        for (size_t i = 0; i < count; ++i) {
            const xui_color c = spans[i].color;
            const xui_text_span r = spans[i].range;
            NSColor *ink = [NSColor colorWithSRGBRed:c.r/255.0 green:c.g/255.0 blue:c.b/255.0 alpha:1];
            [layout addTemporaryAttribute:NSForegroundColorAttributeName value:ink
                forCharacterRange:NSMakeRange(r.start, r.end - r.start)];
        }
        return true;
    }
}

static bool text_view_selection(NSTextView *edit, size_t *start, size_t *end)
{
    const NSRange range = edit.selectedRange;
    NSString *value = edit.string;
    const char *text = value.UTF8String;
    if (!text) return false;
    const size_t length = strlen(text);
    return xui_utf8_offset_from_utf16(text, length, range.location, false, start) &&
        xui_utf8_offset_from_utf16(text, length, NSMaxRange(range), false, end);
}

bool _xui_window_host_get_edit_selection(xui_window_host *host, xui_widget_id slot, size_t *start, size_t *end)
{
    @autoreleasepool {
        NSTextView *edit = slot_text_view(host, slot);
        if (!edit || edit.hasMarkedText) return false;
        return text_view_selection(edit, start, end);
    }
}

bool _xui_window_host_set_edit_selection(xui_window_host *host, xui_widget_id slot, size_t start, size_t end)
{
    @autoreleasepool {
        NSTextView *edit = slot_text_view(host, slot);
        if (!edit || edit.hasMarkedText) return false;
        NSString *value = edit.string;
        const char *text = value.UTF8String;
        if (!text || end > strlen(text)) return false;
        size_t first, last;
        if (!xui_utf8_utf16_length(text, start, &first) || !xui_utf8_utf16_length(text, end, &last)) return false;
        const NSRange range = NSMakeRange(first, last - first);
        edit.selectedRange = range;
        [edit scrollRangeToVisible:range];
        return true;
    }
}

bool _xui_window_host_replace_edit_selection(xui_window_host *host, xui_widget_id slot, const char *text)
{
    @autoreleasepool {
        NSTextView *edit = slot_text_view(host, slot);
        if (!edit || !edit.editable || edit.hasMarkedText || (edit.isFieldEditor && strpbrk(text, "\r\n")))
            return false;
        NSString *value = [NSString stringWithUTF8String:text];
        if (!value) return false;
        size_t start, end;
        if (!text_view_selection(edit, &start, &end)) return false;
        [edit insertText:value replacementRange:edit.selectedRange];
        return true;
    }
}

void _xui_window_host_remove_control(xui_window_host *host, xui_widget_id slot)
{
    NSView *native = [native_window(host).canvas viewWithTag:(NSInteger)slot];
    [native removeFromSuperview];
}

static NSArray<NSMenuItem *> *choice_items(XUIWindowHost *window, xui_widget_id slot,
    const char *const *labels, size_t count)
{
    NSMutableArray<NSMenuItem *> *items = [NSMutableArray arrayWithCapacity:count];
    for (size_t i = 0; i < count; ++i) {
        NSString *label = [NSString stringWithUTF8String:labels[i]];
        if (!label) return nil;
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:label action:@selector(menuChoiceChanged:) keyEquivalent:@""];
        if (!item) return nil;
        item.target = window;
        item.tag = (NSInteger)slot;
        [items addObject:item];
    }
    return items;
}

bool _xui_window_host_attach_choice(xui_window_host *host, const xui_layout_control *control)
{
    @autoreleasepool {
        XUIWindowHost *window = native_window(host);
        NSControl *native;
        if (control->type == XUI_LAYOUT_CONTROL_CHECKBOX) {
            NSString *caption = [NSString stringWithUTF8String:control->text];
            if (!caption) return false;
            native = [NSButton checkboxWithTitle:caption target:window action:@selector(choiceChanged:)];
        } else {
            NSArray<NSMenuItem *> *items = choice_items(window, control->widget, control->items, control->item_count);
            if (!items) return false;
            NSPopUpButton *popup = xui_appkit_dropdown_create(items, control->value - 1);
            xui_appkit_dropdown_set_style(popup, menu_palette(window.canvas.ui));
            native = popup;
        }
        if (!native) return false;
        native.tag = (NSInteger)control->widget;
        [window.canvas addSubview:native];
        if (control->type == XUI_LAYOUT_CONTROL_CHECKBOX)
            ((NSButton *)native).state = control->value ? NSControlStateValueOn : NSControlStateValueOff;
        [window syncControls];
        return true;
    }
}

int _xui_window_host_select_count(xui_window_host *host, xui_widget_id slot)
{
    NSView *native = [native_window(host).canvas viewWithTag:(NSInteger)slot];
    return [native isKindOfClass:NSPopUpButton.class] ? (int)((NSPopUpButton *)native).numberOfItems : -1;
}

bool _xui_window_host_set_select_items(xui_window_host *host, xui_widget_id slot,
    const char *const *items, size_t count, int selected)
{
    @autoreleasepool {
        XUIWindowHost *window = native_window(host);
        NSView *native = [window.canvas viewWithTag:(NSInteger)slot];
        if (![native isKindOfClass:NSPopUpButton.class]) return false;
        NSArray<NSMenuItem *> *choices = choice_items(window, slot, items, count);
        if (!choices) return false;
        xui_appkit_dropdown_set_items((NSPopUpButton *)native, choices, selected - 1);
        return true;
    }
}

bool _xui_window_host_get_choice(xui_window_host *host, const xui_layout_control *control, int *value)
{
    NSView *native = [native_window(host).canvas viewWithTag:(NSInteger)control->widget];
    if (!native) return false;
    if (control->type == XUI_LAYOUT_CONTROL_CHECKBOX)
        *value = ((NSButton *)native).state == NSControlStateValueOn;
    else
        *value = (int)((NSPopUpButton *)native).indexOfSelectedItem + 1;
    return true;
}

bool _xui_window_host_set_choice(xui_window_host *host, const xui_layout_control *control, int value)
{
    NSView *native = [native_window(host).canvas viewWithTag:(NSInteger)control->widget];
    if (!native) return false;
    if (control->type == XUI_LAYOUT_CONTROL_CHECKBOX) {
        ((NSButton *)native).state = value ? NSControlStateValueOn : NSControlStateValueOff;
    } else {
        NSPopUpButton *popup = (NSPopUpButton *)native;
        [popup selectItem:value ? [popup itemAtIndex:value - 1] : nil];
    }
    return true;
}

static NSString *optional_string(const char *text)
{
    return text ? [NSString stringWithUTF8String:text] : nil;
}

static NSView *form_control(const xui_form_field *field)
{
    NSString *value = optional_string(field->value ? field->value : "");
    if (!value) return nil;
    if (!field->option_count) return xui_appkit_form_field(value, nil, field->password);
    NSMutableArray<NSMenuItem *> *items = [NSMutableArray arrayWithCapacity:field->option_count];
    NSInteger selected = 0;
    for (size_t i = 0; i < field->option_count; ++i) {
        NSString *label = optional_string(field->options[i].label);
        NSString *itemValue = optional_string(field->options[i].value);
        if (!label || !itemValue) return nil;
        // A menu can contain two labels with the same text and different values.
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:label action:NULL keyEquivalent:@""];
        item.representedObject = itemValue;
        [items addObject:item];
        if ([value isEqualToString:itemValue]) selected = (NSInteger)i;
    }
    return xui_appkit_dropdown_create(items, selected);
}

static NSString *form_callback(const xui_form *form, NSArray<NSView *> *controls, xui_form_submit_fn callback)
{
    if (!callback) return nil;
    const char *values[XUI_FORM_MAX_FIELDS];
    __attribute__((objc_precise_lifetime)) NSMutableArray<NSString *> *strings =
        [NSMutableArray arrayWithCapacity:form->field_count];
    for (size_t i = 0; i < form->field_count; ++i) {
        NSString *value = form->fields[i].option_count
            ? ((NSPopUpButton *)controls[i]).selectedItem.representedObject
            : ((NSTextField *)controls[i]).stringValue;
        values[i] = value.UTF8String;
        if (!values[i]) return @"Could not read form fields";
        [strings addObject:value];
    }
    const char *message = callback(form->context, values, form->field_count);
    return message ? (optional_string(message) ?: @"Could not submit form") : nil;
}

@interface XUIFormPreview : NSObject <NSTextFieldDelegate>
@property(nonatomic) const xui_form *form;
@property(nonatomic, copy) NSArray<NSView *> *controls;
@property(nonatomic, weak) NSAlert *alert;
@end

@implementation XUIFormPreview
- (void)preview:(id)sender
{
    (void)sender;
    // Keep validation feedback inline while typing, without closing the form.
    self.alert.informativeText = form_callback(_form, _controls, _form->preview) ?: @"";
}

- (void)controlTextDidChange:(NSNotification *)notification
{
    [self preview:notification.object];
}
@end

@interface XUIFormColorField : NSStackView <NSTextFieldDelegate>
@property(nonatomic, strong) NSTextField *text;
@property(nonatomic, strong) NSColorWell *well;
@property(nonatomic, weak) XUIFormPreview *preview;
@end

@implementation XUIFormColorField
- (void)updateSwatch
{
    const char *text = self.text.stringValue.UTF8String;
    size_t length = text ? strlen(text) : 0;
    uint32_t rgba;
    if ((length == 7 || length == 9) && *text == '#' && xui_parse_hex(text + 1, length - 1, &rgba)) {
        if (length == 7) rgba = (rgba << 8) | 255;
        self.well.color = [NSColor colorWithSRGBRed:(rgba >> 24) / 255.0 green:((rgba >> 16) & 255) / 255.0
            blue:((rgba >> 8) & 255) / 255.0 alpha:(rgba & 255) / 255.0];
    }
}

- (void)controlTextDidChange:(NSNotification *)notification
{
    (void)notification;
    [self updateSwatch];
    [self.preview preview:self];
}

- (void)colorChanged:(NSColorWell *)sender
{
    NSColor *c = [sender.color colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
    if (!c) return;
    NSString *rgb = [NSString stringWithFormat:@"#%02lX%02lX%02lX", lround(c.redComponent*255),
        lround(c.greenComponent*255), lround(c.blueComponent*255)];
    self.text.stringValue = self.text.stringValue.length == 9 ?
        [rgb stringByAppendingFormat:@"%02lX", lround(c.alphaComponent*255)] : rgb;
    [self.preview preview:self];
}
@end

static XUIFormColorField *swatch_field(NSTextField *text)
{
    XUIFormColorField *row = [XUIFormColorField new];
    row.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    row.text = text;
    text.delegate = row;
    row.well = [[NSColorWell alloc] initWithFrame:NSMakeRect(0, 0, 42, 24)];
    row.well.target = row;
    row.well.action = @selector(colorChanged:);
    [row addArrangedSubview:text];
    [row addArrangedSubview:row.well];
    [row.well.widthAnchor constraintEqualToConstant:42].active = YES;
    [row updateSwatch];
    return row;
}

xui_form_result _xui_window_host_show_form(xui_window_host *host, const xui_form *form,
    const xui_form_style *style, char *error, size_t capacity)
{
    @autoreleasepool {
        NSString *title = optional_string(form->title);
        NSString *accept = optional_string(form->accept);
        NSString *cancel = optional_string(form->cancel);
        NSString *alternate = optional_string(form->alternate);
        NSString *confirmation = optional_string(form->confirm_alternate);
        NSWindow *owner = native_window(host).window;
        if (!title || !accept || !cancel || (form->alternate && !alternate) ||
            (form->confirm_alternate && !confirmation) || owner.attachedSheet) {
            snprintf(error, capacity, "Could not open the form");
            return XUI_FORM_ERROR;
        }
        NSMutableArray<NSString *> *labels = [NSMutableArray arrayWithCapacity:form->field_count];
        NSMutableArray<NSView *> *controls = [NSMutableArray arrayWithCapacity:form->field_count];
        for (size_t i = 0; i < form->field_count; ++i) {
            NSString *label = optional_string(form->fields[i].label);
            NSView *control = form_control(&form->fields[i]);
            if (!label || !control) {
                snprintf(error, capacity, "Could not create form field");
                return XUI_FORM_ERROR;
            }
            if ([control isKindOfClass:NSPopUpButton.class]) {
                xui_appkit_menu_style palette = menu_palette(native_window(host).canvas.ui);
                if (style) palette = (xui_appkit_menu_style){style->field, style->text, style->outline,
                    style->button, style->button_pressed};
                xui_appkit_dropdown_set_style((NSPopUpButton *)control, palette);
            }
            [labels addObject:label];
            [controls addObject:control];
        }
        NSMutableArray<NSView *> *rows = [controls mutableCopy];
        for (size_t i = 0; i < form->field_count; ++i)
            if (form->fields[i].color_swatch) rows[i] = swatch_field((NSTextField *)controls[i]);
        NSMutableArray *buttons = [NSMutableArray arrayWithObjects:accept, cancel, nil];
        if (alternate) [buttons addObject:alternate];
        NSInteger reset = -1, preview = -1;
        if (form->reset) {
            reset = buttons.count;
            [buttons addObject:optional_string(form->reset) ?: @"Reset"];
        }
        if (form->apply || form->preview_on_enter) {
            preview = buttons.count;
            [buttons addObject:optional_string(form->apply) ?: @"Preview"];
        }
        NSString *explanation = optional_string(form->detail);
        if (form->detail && !explanation) return XUI_FORM_ERROR;
        NSAlert *alert = _xui_appkit_create_form(owner, title, explanation, labels, rows, buttons);
        if (!alert) return XUI_FORM_ERROR;
        if (form->default_cancel) {
            alert.buttons.firstObject.keyEquivalent = @"";
            alert.buttons[1].keyEquivalent = @"\r";
            alert.window.defaultButtonCell = alert.buttons[1].cell;
        } else if (form->preview_on_enter) {
            alert.buttons.firstObject.keyEquivalent = @"";
            alert.buttons[preview].keyEquivalent = @"\r";
        }
        __attribute__((objc_precise_lifetime)) XUIFormPreview *live = [XUIFormPreview new];
        live.form = form;
        live.controls = controls;
        live.alert = alert;
        for (size_t i = 0; form->preview && i < form->field_count; ++i) {
            if (form->fields[i].option_count) {
                NSPopUpButton *popup = (NSPopUpButton *)controls[i];
                popup.target = live;
                popup.action = @selector(preview:);
            } else if (!form->preview_on_enter) {
                if (form->fields[i].color_swatch) ((XUIFormColorField *)rows[i]).preview = live;
                else ((NSTextField *)controls[i]).delegate = live;
            }
        }
        alert.window.initialFirstResponder = form->default_cancel ? alert.buttons[1] : controls.firstObject;
        [owner makeKeyWindow];
        for (;;) {
            const NSModalResponse result = [alert runModal];
            for (NSView *row in rows)
                if ([row isKindOfClass:XUIFormColorField.class]) [((XUIFormColorField *)row).well deactivate];
            if (result == NSAlertThirdButtonReturn && alternate) {
                if (!confirmation) return XUI_FORM_ALTERNATE;
                const NSModalResponse confirmed = xui_appkit_run_form(confirmation, nil, @[], @[], @[cancel, alternate]);
                return confirmed == NSAlertSecondButtonReturn ? XUI_FORM_ALTERNATE : XUI_FORM_CANCELLED;
            }
            if (result < NSAlertFirstButtonReturn || result == NSAlertSecondButtonReturn) return XUI_FORM_CANCELLED;
            NSInteger button = result - NSAlertFirstButtonReturn;
            if (button == reset) {
                for (size_t i = 0; i < form->field_count; ++i) {
                    if (!form->fields[i].reset_value) continue;
                    ((NSTextField *)controls[i]).stringValue = optional_string(form->fields[i].reset_value) ?: @"";
                    if (form->fields[i].color_swatch) [(XUIFormColorField *)rows[i] updateSwatch];
                }
            }
            const BOOL saving = button == 0;
            NSString *detail = form_callback(form, controls, saving ? form->submit : form->preview);
            if (detail) xui_appkit_run_form(title, detail, @[], @[], @[@"OK"]);
            else if (saving) return XUI_FORM_ACCEPTED;
            else alert.informativeText = explanation ?: @"";
        }
    }
}

xui_window_result _xui_window_host_pick_path(xui_window_host *host, xui_dialog_kind kind,
    const xui_dialog_options *options, char **path, char *error, size_t capacity)
{
    *path = NULL;
    @autoreleasepool {
        NSString *title = optional_string(options->title);
        NSString *directory = optional_string(options->directory);
        NSString *name = optional_string(options->name);
        if ((options->title && !title) || (options->directory && !directory) || (options->name && !name)) {
            snprintf(error, capacity, "File dialog options must contain valid UTF-8");
            return XUI_WINDOW_ERROR;
        }
        if (native_window(host).window.attachedSheet) {
            snprintf(error, capacity, "The xui window already has a modal sheet");
            return XUI_WINDOW_ERROR;
        }
        const bool save = kind == XUI_DIALOG_SAVE;
        NSURL *initial = directory.length ? [NSURL fileURLWithPath:directory isDirectory:YES] : nil;
        NSURL *selected;
        const NSModalResponse result = xui_appkit_run_path_dialog(title, initial, name,
            kind == XUI_DIALOG_FOLDER, save, &selected);
        if (result == NSModalResponseCancel) return XUI_WINDOW_NO_RESULT;
        if (result == NSModalResponseOK) {
            const char *text = selected.path.UTF8String;
            if (text) *path = strdup(text);
            if (*path) return XUI_WINDOW_OK;
        }
        snprintf(error, capacity, "Could not read the file dialog result");
        return XUI_WINDOW_ERROR;
    }
}

xui_window_result _xui_window_host_read_clipboard(xui_window_host *host, char **text)
{
    (void)host;
    *text = NULL;
    @autoreleasepool {
        NSString *value = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
        if (!value) return XUI_WINDOW_NO_RESULT;
        const char *utf8 = value.UTF8String;
        if (!utf8 || strlen(utf8) != [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding]) return XUI_WINDOW_ERROR;
        *text = strdup(utf8);
        return *text ? XUI_WINDOW_OK : XUI_WINDOW_ERROR;
    }
}

bool _xui_window_host_write_clipboard(xui_window_host *host, const char *text)
{
    (void)host;
    @autoreleasepool {
        return xui_appkit_write_clipboard([NSString stringWithUTF8String:text]);
    }
}

xui_window_result _xui_window_host_popup_menu(xui_window_host *host, xui_point point, xui_popup_alignment alignment,
    const xui_rect *anchor, const xui_popup_item *items, size_t count, size_t *selected)
{
    @autoreleasepool {
        XUIWindowHost *window = native_window(host);
        NSMenu *menu = [[NSMenu alloc] initWithTitle:@""];
        if (!menu) return XUI_WINDOW_ERROR;
        menu.autoenablesItems = NO;
        for (size_t i = 0; i < count; ++i) {
            const xui_popup_item *item = &items[i];
            if (!item->label) {
                [menu addItem:NSMenuItem.separatorItem];
                continue;
            }
            NSString *title = [NSString stringWithUTF8String:item->label];
            if (!title) return XUI_WINDOW_ERROR;
            NSMenuItem *entry = [menu addItemWithTitle:title action:@selector(popupItemChosen:) keyEquivalent:@""];
            entry.target = window;
            entry.enabled = item->enabled;
            entry.state = item->checked ? NSControlStateValueOn : NSControlStateValueOff;
            entry.tag = (NSInteger)(i + 1);
        }
        window.popupSelection = 0;
        const NSRect bounds = window.canvas.bounds;
        NSRect field = anchor ? NSMakeRect(anchor->x, anchor->y, anchor->width, anchor->height)
                              : NSMakeRect(point.x, point.y, 0, 0);
        xui_appkit_popup_menu(menu, window.canvas, NSOffsetRect(field, NSMinX(bounds), NSMinY(bounds)),
            alignment == XUI_POPUP_ALIGN_RIGHT, menu_palette(window.canvas.ui));
        *selected = (size_t)window.popupSelection;
        return *selected ? XUI_WINDOW_OK : XUI_WINDOW_NO_RESULT;
    }
}
