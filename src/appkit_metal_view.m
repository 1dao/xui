#import "appkit_metal_view.h"
#import <QuartzCore/QuartzCore.h>

@implementation XUIAppKitMetalView {
    NSTrackingArea *_xuiTrackingArea;
}

- (BOOL)isFlipped { return YES; }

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

- (void)mouseMoved:(NSEvent *)event
{
    if (self.ui && xui_pointer_move(self.ui, [self xuiPositionForEvent:event])) [self setNeedsDisplay:YES];
}

- (void)mouseDragged:(NSEvent *)event { [self mouseMoved:event]; }

- (void)mouseExited:(NSEvent *)event
{
    (void)event;
    if (self.ui && xui_pointer_leave(self.ui)) [self setNeedsDisplay:YES];
}

- (void)mouseDown:(NSEvent *)event
{
    if (self.ui && xui_pointer_down(self.ui, [self xuiPositionForEvent:event])) [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent *)event
{
    if (self.ui && xui_pointer_up(self.ui, [self xuiPositionForEvent:event])) [self setNeedsDisplay:YES];
}

- (void)scrollWheel:(NSEvent *)event
{
    const float rows = -event.scrollingDeltaY / (event.hasPreciseScrollingDeltas ? 24 : 1);
    if (self.ui && xui_pointer_scroll(self.ui, [self xuiPositionForEvent:event], rows)) [self setNeedsDisplay:YES];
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
