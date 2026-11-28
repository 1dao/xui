#ifndef XUI_APPKIT_CONTROLS_H
#define XUI_APPKIT_CONTROLS_H

#import <AppKit/AppKit.h>
#include "ui.h"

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

#endif
