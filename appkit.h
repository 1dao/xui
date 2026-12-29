#ifndef XUI_APPKIT_H
#define XUI_APPKIT_H

#import <AppKit/AppKit.h>
#import <MetalKit/MetalKit.h>
#include "metal_renderer.h"

/* Flipped Metal canvas that dispatches primary mouse, wheel and window focus
 * loss events to xui. The host clears the UI pointer before destroying the UI. */
@interface XUIAppKitMetalView : MTKView
@property(nonatomic, assign) xui_ui *ui;
@property(nonatomic, copy) void (^onXuiLayoutChanged)(void);
- (xui_point)xuiPositionForEvent:(NSEvent *)event;
@end

/* Add to the host view and place with xui_appkit_place_control. The splitter
 * state is borrowed. Drag points use the parent's logical coordinates. */
@interface XUIAppKitSplitterView : NSView
@property(nonatomic, assign) xui_splitter *splitter;
@property(nonatomic, copy) void (^onDrag)(xui_point point);
@end

/* An NSTextView with an optional placeholder and an Enter shortcut. The
 * shortcut uses xui's modifier flags and leaves marked text to AppKit. */
@interface XUIAppKitTextView : NSTextView
@property(nonatomic, copy) NSString *placeholder;
@property(nonatomic) unsigned submitModifiers;
@property(nonatomic, copy) void (^onSubmit)(void);
@property(nonatomic, copy) BOOL (^onPaste)(NSPasteboard *board);
- (void)syncScrollSize;
@end

#ifdef __cplusplus
extern "C" {
#endif

/* Encode and present one frame on the view's drawable. The view uses a
 * single-sample BGRA8Unorm color target. Pass YES to wait for GPU completion. */
BOOL xui_appkit_draw_metal_frame(MTKView *view, id<MTLCommandQueue> queue,
    xui_metal_renderer *renderer, const xui_ui *ui, BOOL wait);

/* Bounds are top-left logical points relative to the parent view's bounds.
 * Empty bounds hide the control. The caller owns the native view. */
void xui_appkit_place_control(NSView *control, xui_rect bounds);

/* The control must be a direct subview of the xui host. Sync after layout changes. */
void xui_appkit_sync_slot(NSView *control, const xui_ui *ui, xui_widget_id slot);

/* Call on the main thread. A secure field uses NSSecureTextField. */
NSTextField *xui_appkit_form_field(NSString *value, NSString *placeholder, BOOL secure);
typedef struct {
    xui_color background, text, outline, hover, selected;
} xui_appkit_menu_style;

/* Plain menu items and separators. Anchor uses view coordinates. */
void xui_appkit_popup_menu(NSMenu *menu, NSView *view, NSRect anchor, BOOL right, xui_appkit_menu_style colors);
/* Optional override for dropdowns created below. Indices are zero-based. */
void xui_appkit_dropdown_set_style(NSPopUpButton *popup, xui_appkit_menu_style colors);
NSPopUpButton *xui_appkit_dropdown_create(NSArray<NSMenuItem *> *items, NSInteger selected);
void xui_appkit_dropdown_set_items(NSPopUpButton *popup, NSArray<NSMenuItem *> *items, NSInteger selected);

/* Each native control needs a corresponding label. The caller supplies
 * localized button titles and reads the controls after the modal returns. */
NSModalResponse xui_appkit_run_form(NSString *title, NSString *detail, NSArray<NSString *> *labels,
    NSArray<NSView *> *controls, NSArray<NSString *> *buttons);
NSAlert *_xui_appkit_create_form(NSWindow *owner, NSString *title, NSString *detail, NSArray<NSString *> *labels,
    NSArray<NSView *> *controls, NSArray<NSString *> *buttons);

/* Call on the main thread. Title and initial directory are optional.
 * The completion gets OK with URLs, Cancel, or Abort if a sheet is busy. */
void xui_appkit_pick_paths(NSWindow *owner, NSString *title, NSURL *initial_directory,
    BOOL directories, BOOL multiple, void (^completion)(NSModalResponse, NSArray<NSURL *> *));
NSModalResponse xui_appkit_run_path_dialog(NSString *title, NSURL *initial_directory,
    NSString *initial_name, BOOL directories, BOOL save, NSURL **path);

BOOL xui_appkit_write_clipboard(NSString *text);
/* Copy selected tree text to the general pasteboard on the main thread.
 * Returns NO for an empty selection or a failed copy. */
BOOL xui_appkit_copy_tree_selection(const xui_ui *ui, xui_widget_id tree);

#ifdef __cplusplus
}
#endif
#endif
