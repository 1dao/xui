#import "appkit.h"
#import <QuartzCore/QuartzCore.h>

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
    if (xui_dispatch_input(self.ui, &input) & XUI_INPUT_REDRAW) [self setNeedsDisplay:YES];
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

NSModalResponse xui_appkit_run_form(NSString *title, NSString *detail, NSArray<NSString *> *labels,
    NSArray<NSView *> *controls, NSArray<NSString *> *buttons)
{
    if (labels.count != controls.count) return NSModalResponseAbort;
    NSAlert *alert = [NSAlert new];
    alert.messageText = title;
    if (detail.length) alert.informativeText = detail;
    for (NSString *button in buttons) [alert addButtonWithTitle:button];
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
    return [alert runModal];
}

void xui_appkit_pick_paths(NSWindow *owner, NSString *title, NSURL *initial_directory,
    BOOL directories, BOOL multiple, void (^completion)(NSModalResponse, NSArray<NSURL *> *))
{
    if (!completion) return;
    if (owner.attachedSheet) {
        completion(NSModalResponseAbort, @[]);
        return;
    }
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    if (title) panel.title = title;
    if (initial_directory) panel.directoryURL = initial_directory;
    panel.canChooseFiles = !directories;
    panel.canChooseDirectories = directories;
    panel.allowsMultipleSelection = multiple;
    void (^finished)(NSModalResponse) = ^(NSModalResponse result) {
        completion(result, result == NSModalResponseOK ? panel.URLs : @[]);
    };
    if (owner) [panel beginSheetModalForWindow:owner completionHandler:finished];
    else [panel beginWithCompletionHandler:finished];
}

BOOL xui_appkit_write_clipboard(NSString *text)
{
    if (!text) return NO;
    NSPasteboard *clipboard = NSPasteboard.generalPasteboard;
    [clipboard clearContents];
    return [clipboard setString:text forType:NSPasteboardTypeString];
}
