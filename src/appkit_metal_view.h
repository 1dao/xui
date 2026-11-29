#ifndef XUI_APPKIT_METAL_VIEW_H
#define XUI_APPKIT_METAL_VIEW_H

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

#endif
