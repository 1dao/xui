#import "appkit_metal_view.h"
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
