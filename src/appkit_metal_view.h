#ifndef XUI_APPKIT_METAL_VIEW_H
#define XUI_APPKIT_METAL_VIEW_H

#import <MetalKit/MetalKit.h>
#include "metal_renderer.h"

/* Flipped Metal canvas that forwards primary mouse and wheel events to xui.
 * The host owns the UI and clears the pointer before destroying it. */
@interface XUIAppKitMetalView : MTKView
@property(nonatomic, assign) xui_ui *ui;
- (xui_point)xuiPositionForEvent:(NSEvent *)event;
@end

/* Encode and present one frame on the view's drawable. The view uses a
 * single-sample BGRA8Unorm color target. Pass YES to wait for GPU completion. */
BOOL xui_appkit_draw_metal_frame(MTKView *view, id<MTLCommandQueue> queue,
    xui_metal_renderer *renderer, const xui_ui *ui, BOOL wait);

#endif
