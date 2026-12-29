#import "appkit.h"
#import <QuartzCore/QuartzCore.h>
#include <math.h>
#include <stdlib.h>

static unsigned input_modifiers(NSEvent *event)
{
    const NSEventModifierFlags flags = event.modifierFlags;
    unsigned modifiers = 0;
    if (flags & NSEventModifierFlagShift) modifiers |= XUI_MOD_SHIFT;
    if (flags & NSEventModifierFlagControl) modifiers |= XUI_MOD_CONTROL;
    if (flags & NSEventModifierFlagOption) modifiers |= XUI_MOD_ALT;
    if (flags & NSEventModifierFlagCommand) modifiers |= XUI_MOD_SUPER;
    return modifiers;
}

@implementation XUIAppKitMetalView {
    NSTrackingArea *_xuiTrackingArea;
}

- (BOOL)isFlipped { return YES; }

- (void)dispatchXuiInput:(xui_input_event)input
{
    const unsigned flags = xui_dispatch_input(self.ui, &input);
    if ((flags & XUI_INPUT_LAYOUT) && self.onXuiLayoutChanged) self.onXuiLayoutChanged();
    if (flags & XUI_INPUT_REDRAW) [self setNeedsDisplay:YES];
}

- (void)xuiWindowResignedKey:(NSNotification *)notification
{
    (void)notification;
    [self dispatchXuiInput:(xui_input_event){.type = XUI_INPUT_FOCUS_LOST}];
}

- (void)viewWillMoveToWindow:(NSWindow *)window
{
    NSWindow *previous = self.window;
    if (previous != window) {
        NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
        if (previous) {
            [center removeObserver:self name:NSWindowDidResignKeyNotification object:previous];
            [self xuiWindowResignedKey:nil];
        }
        if (window) {
            [center addObserver:self selector:@selector(xuiWindowResignedKey:)
                name:NSWindowDidResignKeyNotification object:window];
        }
    }
    [super viewWillMoveToWindow:window];
}

- (void)updateTrackingAreas
{
    [super updateTrackingAreas];
    if (_xuiTrackingArea) [self removeTrackingArea:_xuiTrackingArea];
    _xuiTrackingArea = [[NSTrackingArea alloc] initWithRect:NSZeroRect
        options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited |
            NSTrackingActiveInKeyWindow | NSTrackingInVisibleRect owner:self userInfo:nil];
    [self addTrackingArea:_xuiTrackingArea];
}

- (xui_point)xuiPositionForEvent:(NSEvent *)event
{
    const NSPoint point = [self convertPoint:event.locationInWindow fromView:nil];
    const NSPoint origin = self.bounds.origin;
    return (xui_point){point.x - origin.x, point.y - origin.y};
}

- (void)dispatchXuiPointer:(xui_input_type)type event:(NSEvent *)event
{
    const xui_input_event input = {.type = type, .modifiers = input_modifiers(event),
        .data.pointer = {[self xuiPositionForEvent:event], XUI_POINTER_PRIMARY}};
    // AppKit sends drag and release events to the view that received the press.
    [self dispatchXuiInput:input];
}

- (void)mouseMoved:(NSEvent *)event { [self dispatchXuiPointer:XUI_INPUT_POINTER_MOVE event:event]; }
- (void)mouseDragged:(NSEvent *)event { [self mouseMoved:event]; }
- (void)mouseExited:(NSEvent *)event { [self dispatchXuiPointer:XUI_INPUT_POINTER_LEAVE event:event]; }
- (void)mouseDown:(NSEvent *)event { [self dispatchXuiPointer:XUI_INPUT_POINTER_DOWN event:event]; }
- (void)mouseUp:(NSEvent *)event { [self dispatchXuiPointer:XUI_INPUT_POINTER_UP event:event]; }

- (void)scrollWheel:(NSEvent *)event
{
    const CGFloat scale = event.hasPreciseScrollingDeltas ? 24 : 1;
    const xui_input_event input = {.type = XUI_INPUT_SCROLL, .modifiers = input_modifiers(event),
        .data.scroll = {[self xuiPositionForEvent:event], -event.scrollingDeltaX / scale, -event.scrollingDeltaY / scale}};
    [self dispatchXuiInput:input];
}

@end

@implementation XUIAppKitSplitterView

- (void)resetCursorRects
{
    [super resetCursorRects];
    if (self.splitter) {
        NSCursor *cursor = self.splitter->axis == XUI_SPLIT_Y ? NSCursor.resizeUpDownCursor : NSCursor.resizeLeftRightCursor;
        [self addCursorRect:self.bounds cursor:cursor];
    }
}

- (BOOL)mouseDownCanMoveWindow { return NO; }

- (xui_point)logicalPoint:(NSPoint)point
{
    NSView *parent = self.superview;
    const NSRect bounds = parent.bounds;
    return (xui_point){point.x - NSMinX(bounds),
        parent.isFlipped ? point.y - NSMinY(bounds) : NSMaxY(bounds) - point.y};
}

- (void)mouseDown:(NSEvent *)event
{
    NSView *parent = self.superview;
    if (!self.splitter || !parent) return;
    const NSRect frame = self.frame;
    const xui_point origin = [self logicalPoint:NSMakePoint(NSMinX(frame),
        parent.isFlipped ? NSMinY(frame) : NSMaxY(frame))];
    const xui_rect bounds = {origin.x, origin.y, frame.size.width, frame.size.height};
    xui_splitter_begin(self.splitter, bounds, [self logicalPoint:[parent convertPoint:event.locationInWindow fromView:nil]]);
}

- (void)mouseDragged:(NSEvent *)event
{
    NSView *parent = self.superview;
    if (parent && self.splitter && self.splitter->dragging && self.onDrag) {
        self.onDrag([self logicalPoint:[parent convertPoint:event.locationInWindow fromView:nil]]);
    }
}

- (void)cancelDrag
{
    if (self.splitter) xui_splitter_cancel(self.splitter);
}

- (void)mouseUp:(NSEvent *)event
{
    (void)event;
    [self cancelDrag];
}

- (void)setHidden:(BOOL)hidden
{
    if (hidden) [self cancelDrag];
    [super setHidden:hidden];
}

- (void)windowResignedKey:(NSNotification *)notification
{
    (void)notification;
    [self cancelDrag];
}

- (void)viewWillMoveToWindow:(NSWindow *)window
{
    NSWindow *previous = self.window;
    if (previous != window) {
        NSNotificationCenter *center = NSNotificationCenter.defaultCenter;
        if (previous) {
            [center removeObserver:self name:NSWindowDidResignKeyNotification object:previous];
            [self cancelDrag];
        }
        if (window) {
            [center addObserver:self selector:@selector(windowResignedKey:)
                name:NSWindowDidResignKeyNotification object:window];
        }
    }
    [super viewWillMoveToWindow:window];
}

@end

static void submit_text_view(void *context)
{
    void (^submit)(void) = (__bridge void (^)(void))context;
    submit();
}

@implementation XUIAppKitTextView

- (void)paste:(id)sender
{
    if (self.editable && self.onPaste && self.onPaste(NSPasteboard.generalPasteboard)) return;
    [super paste:sender];
}

- (void)setPlaceholder:(NSString *)placeholder
{
    _placeholder = [placeholder copy];
    [self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirtyRect
{
    [super drawRect:dirtyRect];
    if (!self.placeholder.length || self.string.length || self.hasMarkedText) return;
    NSPoint origin = self.textContainerOrigin;
    origin.x += self.textContainer.lineFragmentPadding;
    [self.placeholder drawAtPoint:origin withAttributes:@{
        NSForegroundColorAttributeName: NSColor.placeholderTextColor,
        NSFontAttributeName: self.font ?: [NSFont systemFontOfSize:[NSFont systemFontSize]]
    }];
}

- (BOOL)performKeyEquivalent:(NSEvent *)event
{
    if (self.onPaste && (event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask) == NSEventModifierFlagCommand &&
        [event.charactersIgnoringModifiers isEqualToString:@"v"]) {
        [self paste:nil];
        return YES;
    }
    void (^submit)(void) = self.onSubmit;
    if (submit && event.type == NSEventTypeKeyDown && !self.hasMarkedText) {
        NSString *key = event.charactersIgnoringModifiers;
        if ([key isEqualToString:@"\r"] || [key isEqualToString:@"\003"]) {
            const xui_input_event input = {.type = XUI_INPUT_KEY_DOWN, .modifiers = input_modifiers(event),
                .data.key = {XUI_KEY_ENTER, event.isARepeat}};
            const xui_button_action action = {XUI_KEY_ENTER, self.submitModifiers, submit_text_view, (__bridge void *)submit};
            if (xui_dispatch_button_shortcut(&action, &input, true)) return YES;
        }
    }
    return [super performKeyEquivalent:event];
}

- (void)syncScrollSize
{
    NSScrollView *scroll = self.enclosingScrollView;
    if (!scroll) return;
    const NSSize area = scroll.contentSize;
    if (area.width <= 0 || area.height <= 0) return;
    self.minSize = NSMakeSize(0, area.height);
    const NSSize current = self.frame.size;
    if (current.width != area.width || current.height < area.height)
        [self setFrameSize:NSMakeSize(area.width, fmax(current.height, area.height))];
}

@end

BOOL xui_appkit_draw_metal_frame(MTKView *view, id<MTLCommandQueue> queue,
    xui_metal_renderer *renderer, const xui_ui *ui, BOOL wait)
{
    if (!view || !queue || !renderer || !ui) return NO;
    const NSSize size = view.bounds.size;
    if (size.width <= 0 || size.height <= 0) return NO;
    MTLRenderPassDescriptor *pass = view.currentRenderPassDescriptor;
    id<CAMetalDrawable> drawable = view.currentDrawable;
    if (!pass || !drawable) return NO;
    id<MTLTexture> texture = drawable.texture;
    if (!texture.width || !texture.height || texture.width > UINT32_MAX || texture.height > UINT32_MAX)
        return NO;
    id<MTLCommandBuffer> commands = [queue commandBuffer];
    id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
    if (!encoder) return NO;
    const BOOL rendered = xui_metal_draw(renderer, ui, (__bridge void *)encoder, size.width, size.height,
        (uint32_t)texture.width, (uint32_t)texture.height);
    [encoder endEncoding];
    [commands presentDrawable:drawable];
    [commands commit];
    if (!wait) return rendered;
    [commands waitUntilCompleted];
    return rendered && commands.status == MTLCommandBufferStatusCompleted;
}

void xui_appkit_place_control(NSView *control, xui_rect bounds)
{
    NSView *parent = control.superview;
    control.hidden = !(bounds.width > 0 && bounds.height > 0);
    if (control.hidden || !parent) return;
    const NSRect area = parent.bounds;
    const CGFloat y = parent.isFlipped ? NSMinY(area) + bounds.y : NSMaxY(area) - bounds.y - bounds.height;
    control.frame = NSMakeRect(NSMinX(area) + bounds.x, y, bounds.width, bounds.height);
}

void xui_appkit_sync_slot(NSView *control, const xui_ui *ui, xui_widget_id slot)
{
    xui_rect bounds = {0};
    xui_get_visible_bounds(ui, slot, &bounds);
    xui_appkit_place_control(control, bounds);
}

NSTextField *xui_appkit_form_field(NSString *value, NSString *placeholder, BOOL secure)
{
    NSTextField *field = secure ? [[NSSecureTextField alloc] initWithFrame:NSZeroRect] :
        [[NSTextField alloc] initWithFrame:NSZeroRect];
    field.stringValue = value ?: @"";
    field.placeholderString = placeholder;
    field.cell.scrollable = YES;
    field.translatesAutoresizingMaskIntoConstraints = NO;
    [field.widthAnchor constraintGreaterThanOrEqualToConstant:330].active = YES;
    return field;
}

void xui_appkit_dropdown_set_items(NSPopUpButton *popup, NSArray<NSMenuItem *> *items, NSInteger selected)
{
    [popup removeAllItems];
    for (NSMenuItem *item in items) [popup.menu addItem:item];
    [popup selectItem:selected >= 0 && (NSUInteger)selected < items.count ? items[(NSUInteger)selected] : nil];
}

NSPopUpButton *xui_appkit_dropdown_create(NSArray<NSMenuItem *> *items, NSInteger selected)
{
    NSPopUpButton *popup = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    xui_appkit_dropdown_set_items(popup, items, selected);
    return popup;
}

NSAlert *_xui_appkit_create_form(NSWindow *owner, NSString *title, NSString *detail, NSArray<NSString *> *labels,
    NSArray<NSView *> *controls, NSArray<NSString *> *buttons)
{
    if (labels.count != controls.count) return nil;
    NSAlert *alert = [NSAlert new];
    alert.messageText = title;
    if (detail.length) alert.informativeText = detail;
    for (NSString *button in buttons) [alert addButtonWithTitle:button];
    if (owner) alert.window.appearance = owner.effectiveAppearance;
    if (controls.count) {
        NSMutableArray *rows = [NSMutableArray arrayWithCapacity:controls.count];
        for (NSUInteger i = 0; i < controls.count; ++i) {
            NSTextField *label = [NSTextField labelWithString:labels[i]];
            [rows addObject:@[label, controls[i]]];
        }
        NSGridView *grid = [NSGridView gridViewWithViews:rows];
        grid.rowSpacing = 9;
        grid.columnSpacing = 12;
        [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
        [grid columnAtIndex:1].xPlacement = NSGridCellPlacementFill;
        grid.frame = (NSRect){NSZeroPoint, grid.fittingSize};
        alert.accessoryView = grid;
        [alert.window setInitialFirstResponder:controls.firstObject];
    }
    return alert;
}

NSModalResponse xui_appkit_run_form(NSString *title, NSString *detail, NSArray<NSString *> *labels,
    NSArray<NSView *> *controls, NSArray<NSString *> *buttons)
{
    NSAlert *alert = _xui_appkit_create_form(NSApp.keyWindow, title, detail, labels, controls, buttons);
    return alert ? [alert runModal] : NSModalResponseAbort;
}

static NSOpenPanel *create_open_panel(BOOL directories, BOOL multiple)
{
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseFiles = !directories;
    panel.canChooseDirectories = directories;
    panel.allowsMultipleSelection = multiple;
    return panel;
}

static void configure_path_panel(NSSavePanel *panel, NSString *title, NSURL *initial_directory)
{
    if (title) panel.title = title;
    if (initial_directory) panel.directoryURL = initial_directory;
}

void xui_appkit_pick_paths(NSWindow *owner, NSString *title, NSURL *initial_directory,
    BOOL directories, BOOL multiple, void (^completion)(NSModalResponse, NSArray<NSURL *> *))
{
    if (!completion) return;
    if (owner.attachedSheet) {
        completion(NSModalResponseAbort, @[]);
        return;
    }
    NSOpenPanel *panel = create_open_panel(directories, multiple);
    configure_path_panel(panel, title, initial_directory);
    void (^finished)(NSModalResponse) = ^(NSModalResponse result) {
        completion(result, result == NSModalResponseOK ? panel.URLs : @[]);
    };
    if (owner) [panel beginSheetModalForWindow:owner completionHandler:finished];
    else [panel beginWithCompletionHandler:finished];
}

NSModalResponse xui_appkit_run_path_dialog(NSString *title, NSURL *initial_directory,
    NSString *initial_name, BOOL directories, BOOL save, NSURL **path)
{
    if (!path) return NSModalResponseAbort;
    *path = nil;
    NSSavePanel *panel = save ? [NSSavePanel savePanel] : create_open_panel(directories, NO);
    if (!panel) return NSModalResponseAbort;
    configure_path_panel(panel, title, initial_directory);
    if (save && initial_name) panel.nameFieldStringValue = initial_name;
    const NSModalResponse response = [panel runModal];
    if (response == NSModalResponseOK) *path = panel.URL;
    return response;
}

BOOL xui_appkit_write_clipboard(NSString *text)
{
    if (!text) return NO;
    NSPasteboard *clipboard = NSPasteboard.generalPasteboard;
    [clipboard clearContents];
    return [clipboard setString:text forType:NSPasteboardTypeString];
}

BOOL xui_appkit_copy_tree_selection(const xui_ui *ui, xui_widget_id tree)
{
    char *selected = NULL;
    if (!xui_tree_read_selection(ui, tree, &selected) || !selected) return NO;
    NSString *text = [[NSString alloc] initWithUTF8String:selected];
    free(selected);
    return xui_appkit_write_clipboard(text);
}
