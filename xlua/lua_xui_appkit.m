#import "appkit.h"
#include "lua_xui_host.h"
#include "utils.h"

#include <stdio.h>
#include <string.h>

@interface XUILuaTextArea : NSScrollView
@property(nonatomic, assign) NSInteger tag;
@property(nonatomic, assign) BOOL readOnly;
@property(nonatomic, assign) BOOL inputDisabled;
@end

@implementation XUILuaTextArea
- (NSView *)hitTest:(NSPoint)point
{
    return self.inputDisabled ? nil : [super hitTest:point];
}
@end

@interface XUILuaSplitterView : XUIAppKitSplitterView
@property(nonatomic, assign) NSInteger tag;
@end

@implementation XUILuaSplitterView
@end

@interface XUILuaCanvas : XUIAppKitMetalView
@property(nonatomic, assign) xui_lua_context_menu contextMenuEvent;
@property(nonatomic, assign) void *contextMenuContext;
@end

@implementation XUILuaCanvas
- (NSMenu *)menuForEvent:(NSEvent *)event
{
    if (self.contextMenuEvent)
        self.contextMenuEvent(self.contextMenuContext, [self xuiPositionForEvent:event]);
    return nil;
}
@end

@interface XUILuaWindow : NSObject <NSWindowDelegate, MTKViewDelegate, NSTextFieldDelegate, NSTextViewDelegate>
@property(nonatomic, strong) NSWindow *window;
@property(nonatomic, strong) XUILuaCanvas *canvas;
@property(nonatomic, strong) id<MTLCommandQueue> queue;
@property(nonatomic, assign) xui_metal_renderer *renderer;
@property(nonatomic, assign) BOOL closed;
@property(nonatomic, assign) xui_lua_control_event controlEvent;
@property(nonatomic, assign) xui_lua_shortcut_event shortcutEvent;
@property(nonatomic, assign) xui_lua_layout_update layoutUpdate;
@property(nonatomic, assign) void *controlContext;
@property(nonatomic, assign) NSInteger popupSelection;
- (void)syncControls;
- (void)choiceChanged:(NSControl *)control;
- (void)menuChoiceChanged:(NSMenuItem *)item;
- (void)popupItemChosen:(NSMenuItem *)item;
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
    self.layoutUpdate(self.controlContext);
    [self syncControls];
}

- (void)syncControls
{
    for (NSView *view in self.canvas.subviews) {
        if ([view isKindOfClass:XUILuaSplitterView.class]) {
            const xui_widget_id divider = (xui_widget_id)view.tag;
            xui_appkit_sync_slot(view, self.canvas.ui, divider);
            if (!xui_is_enabled(self.canvas.ui, divider)) view.hidden = YES;
            continue;
        }
        if (![view isKindOfClass:NSControl.class] && ![view isKindOfClass:XUILuaTextArea.class]) continue;
        const xui_widget_id slot = (xui_widget_id)view.tag;
        const BOOL enabled = xui_is_enabled(self.canvas.ui, slot);
        if ([view isKindOfClass:NSTextField.class]) {
            NSTextField *edit = (NSTextField *)view;
            if (!enabled && edit.currentEditor) [self.window makeFirstResponder:nil];
            edit.enabled = enabled;
        } else if ([view isKindOfClass:XUILuaTextArea.class]) {
            XUILuaTextArea *area = (XUILuaTextArea *)view;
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
    XUILuaTextArea *area = (XUILuaTextArea *)editor.enclosingScrollView;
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

static xui_widget_id focused_edit(XUILuaWindow *window)
{
    NSResponder *responder = window.window.firstResponder;
    if (![responder isKindOfClass:NSTextView.class]) return XUI_INVALID_WIDGET;
    for (NSView *view in window.canvas.subviews) {
        if ([view isKindOfClass:XUILuaTextArea.class] && ((XUILuaTextArea *)view).documentView == responder)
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
    if (!target.isKeyWindow || ![target.delegate isKindOfClass:XUILuaWindow.class]) return false;
    XUILuaWindow *window = (XUILuaWindow *)target.delegate;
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

xui_lua_host *xui_lua_host_create(xui_ui *ui, int width, int height, const char *title,
    xui_lua_control_event control_event, xui_lua_shortcut_event shortcut_event,
    xui_lua_layout_update layout_update, xui_lua_context_menu context_menu, void *context)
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
        host.canvas = [[XUILuaCanvas alloc] initWithFrame:bounds device:device];
        if (!host.window || !host.canvas) return NULL;
        host.window.releasedWhenClosed = NO;
        host.window.title = caption;
        host.window.delegate = host;
        host.window.acceptsMouseMovedEvents = YES;
        host.canvas.ui = ui;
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
        return (xui_lua_host *)(__bridge_retained void *)host;
    }
}

void xui_lua_host_destroy(xui_lua_host *host)
{
    if (!host) return;
    @autoreleasepool {
        XUILuaWindow *window = (__bridge_transfer XUILuaWindow *)(void *)host;
        for (NSView *view in window.canvas.subviews) {
            if (![view isKindOfClass:XUILuaSplitterView.class]) continue;
            XUILuaSplitterView *splitter = (XUILuaSplitterView *)view;
            splitter.splitter = NULL;
            splitter.onDrag = nil;
        }
        window.canvas.delegate = nil;
        window.canvas.contextMenuEvent = NULL;
        window.canvas.ui = NULL;
        window.window.delegate = nil;
        if (!window.closed) [window.window close];
    }
}

bool xui_lua_host_closed(const xui_lua_host *host)
{
    return !host || native_window(host).closed;
}

xui_text_layout xui_lua_host_text_layout(xui_lua_host *host)
{
    return xui_metal_text_layout(native_window(host).renderer);
}

bool xui_lua_host_step(xui_lua_host *host, int wait_ms, char *error, size_t capacity)
{
    if (!NSThread.isMainThread) {
        snprintf(error, capacity, "xui must run on the AppKit main thread");
        return false;
    }
    if (xui_lua_host_closed(host)) return true;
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
        if (!xui_lua_host_closed(host)) [native_window(host).window displayIfNeeded];
    }
    return true;
}

void xui_lua_host_redraw(xui_lua_host *host)
{
    [native_window(host).canvas setNeedsDisplay:YES];
}

void xui_lua_host_sync_controls(xui_lua_host *host)
{
    [native_window(host) syncControls];
}

bool xui_lua_host_focus_edit(xui_lua_host *host, xui_widget_id slot)
{
    XUILuaWindow *window = native_window(host);
    NSView *control = [window.canvas viewWithTag:(NSInteger)slot];
    if (!control || control.isHiddenOrHasHiddenAncestor || !xui_is_enabled(window.canvas.ui, slot)) return false;
    if ([control isKindOfClass:NSTextField.class])
        return [window.window makeFirstResponder:control];
    if ([control isKindOfClass:XUILuaTextArea.class])
        return [window.window makeFirstResponder:((XUILuaTextArea *)control).documentView];
    return false;
}

xui_widget_id xui_lua_host_focused_edit(xui_lua_host *host)
{
    return focused_edit(native_window(host));
}

void xui_lua_host_focus_canvas(xui_lua_host *host)
{
    XUILuaWindow *window = native_window(host);
    if (![window.window makeFirstResponder:window.canvas])
        [window.window makeFirstResponder:nil];
}

bool xui_lua_host_attach_splitter(xui_lua_host *host, xui_widget_id divider,
    xui_splitter *state, xui_lua_splitter_drag drag, void *context)
{
    XUILuaWindow *window = native_window(host);
    XUILuaSplitterView *view = [[XUILuaSplitterView alloc] initWithFrame:NSZeroRect];
    if (!view) return false;
    view.tag = (NSInteger)divider;
    view.splitter = state;
    view.onDrag = ^(xui_point point) { drag(context, point); };
    [window.canvas addSubview:view positioned:NSWindowAbove relativeTo:nil];
    return true;
}

bool xui_lua_host_attach_edit(xui_lua_host *host, xui_widget_id slot, const char *text, xui_edit_mode mode)
{
    @autoreleasepool {
        XUILuaWindow *window = native_window(host);
        if ([window.canvas viewWithTag:(NSInteger)slot]) return false;
        NSString *value = [NSString stringWithUTF8String:text];
        if (!value) return false;
        NSView *control;
        if (mode == XUI_EDIT_SINGLE_LINE) {
            NSTextField *edit = [NSTextField textFieldWithString:value];
            edit.tag = (NSInteger)slot;
            edit.usesSingleLineMode = YES;
            edit.delegate = window;
            control = edit;
        } else {
            XUILuaTextArea *scroll = [[XUILuaTextArea alloc] initWithFrame:NSMakeRect(0, 0, 1, 1)];
            scroll.tag = (NSInteger)slot;
            scroll.readOnly = mode == XUI_EDIT_READ_ONLY;
            scroll.hasVerticalScroller = YES;
            scroll.borderType = NSBezelBorder;
            NSTextView *edit = [[NSTextView alloc] initWithFrame:scroll.contentView.bounds];
            edit.richText = NO;
            edit.allowsUndo = mode != XUI_EDIT_READ_ONLY;
            edit.editable = mode != XUI_EDIT_READ_ONLY;
            edit.verticallyResizable = YES;
            edit.autoresizingMask = NSViewWidthSizable;
            edit.textContainer.widthTracksTextView = YES;
            edit.font = [NSFont systemFontOfSize:[NSFont systemFontSize]];
            edit.string = value;
            edit.delegate = window;
            scroll.documentView = edit;
            control = scroll;
        }
        [window.canvas addSubview:control];
        [window syncControls];
        return true;
    }
}

char *xui_lua_host_get_edit_text(xui_lua_host *host, xui_widget_id slot)
{
    @autoreleasepool {
        NSView *control = [native_window(host).canvas viewWithTag:(NSInteger)slot];
        NSString *value;
        if ([control isKindOfClass:XUILuaTextArea.class]) {
            value = ((NSTextView *)((XUILuaTextArea *)control).documentView).string;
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

bool xui_lua_host_set_edit_text(xui_lua_host *host, xui_widget_id slot, const char *text)
{
    @autoreleasepool {
        NSView *control = [native_window(host).canvas viewWithTag:(NSInteger)slot];
        NSString *value = [NSString stringWithUTF8String:text];
        if (!control || !value) return false;
        if ([control isKindOfClass:XUILuaTextArea.class]) {
            NSTextView *edit = (NSTextView *)((XUILuaTextArea *)control).documentView;
            edit.string = value;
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

static NSTextView *slot_text_view(xui_lua_host *host, xui_widget_id slot)
{
    NSView *control = [native_window(host).canvas viewWithTag:(NSInteger)slot];
    if ([control isKindOfClass:XUILuaTextArea.class])
        return (NSTextView *)((XUILuaTextArea *)control).documentView;
    if ([control isKindOfClass:NSTextField.class]) {
        NSText *editor = ((NSTextField *)control).currentEditor;
        if ([editor isKindOfClass:NSTextView.class]) return (NSTextView *)editor;
    }
    return nil;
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

bool xui_lua_host_get_edit_selection(xui_lua_host *host, xui_widget_id slot, size_t *start, size_t *end)
{
    @autoreleasepool {
        NSTextView *edit = slot_text_view(host, slot);
        if (!edit || edit.hasMarkedText) return false;
        return text_view_selection(edit, start, end);
    }
}

bool xui_lua_host_set_edit_selection(xui_lua_host *host, xui_widget_id slot, size_t start, size_t end)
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

bool xui_lua_host_replace_edit_selection(xui_lua_host *host, xui_widget_id slot, const char *text)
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

void xui_lua_host_remove_control(xui_lua_host *host, xui_widget_id slot)
{
    NSView *native = [native_window(host).canvas viewWithTag:(NSInteger)slot];
    [native removeFromSuperview];
}

static bool set_popup_items(XUILuaWindow *window, NSPopUpButton *popup, xui_widget_id slot,
    const char *const *labels, size_t count, int selected)
{
    NSMutableArray<NSMenuItem *> *items = [NSMutableArray arrayWithCapacity:count];
    for (size_t i = 0; i < count; ++i) {
        NSString *label = [NSString stringWithUTF8String:labels[i]];
        if (!label) return false;
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:label action:@selector(menuChoiceChanged:) keyEquivalent:@""];
        if (!item) return false;
        item.target = window;
        item.tag = (NSInteger)slot;
        [items addObject:item];
    }
    [popup removeAllItems];
    for (NSMenuItem *item in items) [popup.menu addItem:item];
    [popup selectItem:selected ? [popup itemAtIndex:selected - 1] : nil];
    return true;
}

bool xui_lua_host_attach_choice(xui_lua_host *host, const xui_layout_control *control)
{
    @autoreleasepool {
        XUILuaWindow *window = native_window(host);
        NSControl *native;
        if (control->type == XUI_LAYOUT_CONTROL_CHECKBOX) {
            NSString *caption = [NSString stringWithUTF8String:control->text];
            if (!caption) return false;
            native = [NSButton checkboxWithTitle:caption target:window action:@selector(choiceChanged:)];
            if (@available(macOS 10.14, *)) native.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        } else {
            NSPopUpButton *popup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
            if (!popup || !set_popup_items(window, popup, control->widget, control->items,
                    control->item_count, control->value)) return false;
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

int xui_lua_host_select_count(xui_lua_host *host, xui_widget_id slot)
{
    NSView *native = [native_window(host).canvas viewWithTag:(NSInteger)slot];
    return [native isKindOfClass:NSPopUpButton.class] ? (int)((NSPopUpButton *)native).numberOfItems : -1;
}

bool xui_lua_host_set_select_items(xui_lua_host *host, xui_widget_id slot,
    const char *const *items, size_t count, int selected)
{
    @autoreleasepool {
        XUILuaWindow *window = native_window(host);
        NSView *native = [window.canvas viewWithTag:(NSInteger)slot];
        return [native isKindOfClass:NSPopUpButton.class] &&
            set_popup_items(window, (NSPopUpButton *)native, slot, items, count, selected);
    }
}

bool xui_lua_host_get_choice(xui_lua_host *host, const xui_layout_control *control, int *value)
{
    NSView *native = [native_window(host).canvas viewWithTag:(NSInteger)control->widget];
    if (!native) return false;
    if (control->type == XUI_LAYOUT_CONTROL_CHECKBOX)
        *value = ((NSButton *)native).state == NSControlStateValueOn;
    else
        *value = (int)((NSPopUpButton *)native).indexOfSelectedItem + 1;
    return true;
}

bool xui_lua_host_set_choice(xui_lua_host *host, const xui_layout_control *control, int value)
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

xui_lua_host_result xui_lua_host_pick_path(xui_lua_host *host, xui_lua_dialog_kind kind,
    const xui_lua_dialog_options *options, char **path, char *error, size_t capacity)
{
    *path = NULL;
    @autoreleasepool {
        NSString *title = optional_string(options->title);
        NSString *directory = optional_string(options->directory);
        NSString *name = optional_string(options->name);
        if ((options->title && !title) || (options->directory && !directory) || (options->name && !name)) {
            snprintf(error, capacity, "File dialog options must contain valid UTF-8");
            return XUI_HOST_ERROR;
        }
        if (native_window(host).window.attachedSheet) {
            snprintf(error, capacity, "The xui window already has a modal sheet");
            return XUI_HOST_ERROR;
        }
        const bool save = kind == XUI_DIALOG_SAVE;
        NSURL *initial = directory.length ? [NSURL fileURLWithPath:directory isDirectory:YES] : nil;
        NSURL *selected;
        const NSModalResponse result = xui_appkit_run_path_dialog(title, initial, name,
            kind == XUI_DIALOG_FOLDER, save, &selected);
        if (result == NSModalResponseCancel) return XUI_HOST_NO_RESULT;
        if (result == NSModalResponseOK) {
            const char *text = selected.path.UTF8String;
            if (text) *path = strdup(text);
            if (*path) return XUI_HOST_OK;
        }
        snprintf(error, capacity, "Could not read the file dialog result");
        return XUI_HOST_ERROR;
    }
}

xui_lua_host_result xui_lua_host_read_clipboard(xui_lua_host *host, char **text)
{
    (void)host;
    *text = NULL;
    @autoreleasepool {
        NSString *value = [NSPasteboard.generalPasteboard stringForType:NSPasteboardTypeString];
        if (!value) return XUI_HOST_NO_RESULT;
        const char *utf8 = value.UTF8String;
        if (!utf8 || strlen(utf8) != [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding]) return XUI_HOST_ERROR;
        *text = strdup(utf8);
        return *text ? XUI_HOST_OK : XUI_HOST_ERROR;
    }
}

bool xui_lua_host_write_clipboard(xui_lua_host *host, const char *text)
{
    (void)host;
    @autoreleasepool {
        return xui_appkit_write_clipboard([NSString stringWithUTF8String:text]);
    }
}

xui_lua_host_result xui_lua_host_popup_menu(xui_lua_host *host, xui_point point,
    const xui_lua_popup_item *items, size_t count, size_t *selected)
{
    @autoreleasepool {
        XUILuaWindow *window = native_window(host);
        NSMenu *menu = [[NSMenu alloc] initWithTitle:@""];
        if (!menu) return XUI_HOST_ERROR;
        menu.autoenablesItems = NO;
        for (size_t i = 0; i < count; ++i) {
            const xui_lua_popup_item *item = &items[i];
            if (!item->label) {
                [menu addItem:NSMenuItem.separatorItem];
                continue;
            }
            NSString *title = [NSString stringWithUTF8String:item->label];
            if (!title) return XUI_HOST_ERROR;
            NSMenuItem *entry = [menu addItemWithTitle:title action:@selector(popupItemChosen:) keyEquivalent:@""];
            entry.target = window;
            entry.enabled = item->enabled;
            entry.state = item->checked ? NSControlStateValueOn : NSControlStateValueOff;
            entry.tag = (NSInteger)(i + 1);
        }
        window.popupSelection = 0;
        const NSRect bounds = window.canvas.bounds;
        [menu popUpMenuPositioningItem:nil atLocation:NSMakePoint(NSMinX(bounds) + point.x,
            NSMinY(bounds) + point.y) inView:window.canvas];
        *selected = (size_t)window.popupSelection;
        return *selected ? XUI_HOST_OK : XUI_HOST_NO_RESULT;
    }
}
