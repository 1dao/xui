#ifndef XUI_APPKIT_H
#define XUI_APPKIT_H

#import <AppKit/AppKit.h>
#import <MetalKit/MetalKit.h>
#include "metal_renderer.h"

/* Flipped Metal canvas that dispatches primary mouse, wheel and window focus
 * loss events to xui. The host clears the UI pointer before destroying the UI. */
@interface XUIAppKitMetalView : MTKView
@property(nonatomic, assign) xui_ui *ui;
- (xui_point)xuiPositionForEvent:(NSEvent *)event;
@end

/* Encode and present one frame on the view's drawable. The view uses a
 * single-sample BGRA8Unorm color target. Pass YES to wait for GPU completion. */
BOOL xui_appkit_draw_metal_frame(MTKView *view, id<MTLCommandQueue> queue,
    xui_metal_renderer *renderer, const xui_ui *ui, BOOL wait);

/* Bounds are top-left logical points relative to the parent view's bounds.
 * Empty bounds hide the control. The caller owns the native view. */
static inline void xui_appkit_place_control(NSView *control, xui_rect bounds)
{
    NSView *parent = control.superview;
    control.hidden = !(bounds.width > 0 && bounds.height > 0);
    if (control.hidden || !parent) return;
    const NSRect area = parent.bounds;
    const CGFloat y = parent.isFlipped ? NSMinY(area) + bounds.y : NSMaxY(area) - bounds.y - bounds.height;
    control.frame = NSMakeRect(NSMinX(area) + bounds.x, y, bounds.width, bounds.height);
}

/* The control must be a direct subview of the xui host. Sync after layout changes. */
static inline void xui_appkit_sync_slot(NSView *control, const xui_ui *ui, xui_widget_id slot)
{
    xui_rect bounds = {0};
    xui_get_visible_bounds(ui, slot, &bounds);
    xui_appkit_place_control(control, bounds);
}

/* Call on the main thread. A secure field uses NSSecureTextField. */
static inline NSTextField *xui_appkit_form_field(NSString *value, NSString *placeholder, BOOL secure)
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

/* Each native control needs a corresponding label. The caller supplies
 * localized button titles and reads the controls after the modal returns. */
static inline NSModalResponse xui_appkit_run_form(NSString *title, NSString *detail, NSArray<NSString *> *labels,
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

/* Call on the main thread. Title and initial directory are optional.
 * The completion gets OK with URLs, Cancel, or Abort if a sheet is busy. */
static inline void xui_appkit_pick_paths(NSWindow *owner, NSString *title, NSURL *initial_directory,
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

static inline BOOL xui_appkit_write_clipboard(NSString *text)
{
    if (!text) return NO;
    NSPasteboard *clipboard = NSPasteboard.generalPasteboard;
    [clipboard clearContents];
    return [clipboard setString:text forType:NSPasteboardTypeString];
}

#endif
