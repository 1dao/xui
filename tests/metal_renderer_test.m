#include "metal_renderer.h"

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>

#include <stdio.h>
#include <stdlib.h>

#define CHECK(condition) do { \
    if (!(condition)) { fprintf(stderr, "line %d: %s\n", __LINE__, #condition); exit(1); } \
} while (0)

static uint32_t pixel(const uint8_t *data, size_t pitch, unsigned x, unsigned y)
{
    const uint8_t *bgra = data + y * pitch + x * 4;
    return (uint32_t)bgra[2] << 16 | (uint32_t)bgra[1] << 8 | bgra[0];
}

int main(void)
{
    @autoreleasepool {
        id<MTLDevice> device = MTLCreateSystemDefaultDevice();
        CHECK(device);
        xui_metal_renderer *renderer = xui_metal_create((__bridge void *)device);
        CHECK(renderer);
        xui_point extent;
        CHECK(xui_metal_measure_text("中文", 13, &extent) && extent.x > 0 && extent.y > 0);

        const uint8_t rgba[] = {255, 0, 0, 255, 0, 0, 255, 255};
        xui_texture image = xui_metal_create_texture(renderer, rgba, sizeof(rgba), 2, 1, sizeof(rgba));
        CHECK(image && !xui_metal_create_texture(renderer, rgba, sizeof(rgba) - 1, 2, 1, sizeof(rgba)));
        xui_ui *ui = xui_create((xui_color){0, 0, 0, 255});
        CHECK(ui);
        xui_resize(ui, 80, 48);
        xui_widget_id panel = xui_add_panel(ui, XUI_ROOT, (xui_rect){2, 2, 12, 12},
            (xui_color){255, 0, 0, 255});
        CHECK(panel != XUI_INVALID_WIDGET);
        CHECK(xui_add_panel(ui, panel, (xui_rect){6, 6, 12, 12}, (xui_color){0, 255, 0, 255}) != XUI_INVALID_WIDGET);
        CHECK(xui_add_image(ui, XUI_ROOT, (xui_rect){24, 2, 12, 12}, image,
            (xui_rect){1, 0, 1, 1}) != XUI_INVALID_WIDGET);
        CHECK(xui_add_panel(ui, XUI_ROOT, (xui_rect){42, 2, 12, 12},
            (xui_color){255, 255, 255, 128}) != XUI_INVALID_WIDGET);
        CHECK(xui_add_label(ui, XUI_ROOT, (xui_rect){2, 18, 72, 26}, "中文", 13,
            (xui_color){255, 255, 255, 255}) != XUI_INVALID_WIDGET);

        enum { width = 160, height = 96, pitch = 768 };
        MTLTextureDescriptor *description = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
            width:width height:height mipmapped:NO];
        description.storageMode = MTLStorageModePrivate;
        description.usage = MTLTextureUsageRenderTarget;
        id<MTLTexture> target = [device newTextureWithDescriptor:description];
        id<MTLBuffer> readback = [device newBufferWithLength:pitch * height options:MTLResourceStorageModeShared];
        CHECK(target && readback);
        MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
        pass.colorAttachments[0].texture = target;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLCommandQueue> queue = [device newCommandQueue];
        id<MTLCommandBuffer> commands = [queue commandBuffer];
        id<MTLRenderCommandEncoder> encoder = [commands renderCommandEncoderWithDescriptor:pass];
        CHECK(encoder && xui_metal_draw(renderer, ui, (__bridge void *)encoder, 80, 48, width, height));
        [encoder endEncoding];
        id<MTLBlitCommandEncoder> blit = [commands blitCommandEncoder];
        CHECK(blit);
        [blit copyFromTexture:target sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
            sourceSize:MTLSizeMake(width, height, 1) toBuffer:readback destinationOffset:0
            destinationBytesPerRow:pitch destinationBytesPerImage:pitch * height];
        [blit endEncoding];
        [commands commit];
        [commands waitUntilCompleted];
        CHECK(commands.status == MTLCommandBufferStatusCompleted);

        const uint8_t *data = readback.contents;
        CHECK(data && pixel(data, pitch, 8, 8) == 0xff0000);
        CHECK(pixel(data, pitch, 20, 20) == 0x00ff00);
        CHECK(pixel(data, pitch, 32, 20) == 0);
        CHECK(pixel(data, pitch, 64, 12) == 0x0000ff);
        CHECK(pixel(data, pitch, 92, 12) == 0x808080);
        size_t text_pixels = 0;
        for (unsigned y = 36; y < 88; ++y) {
            for (unsigned x = 4; x < 148; ++x) {
                if (pixel(data, pitch, x, y) > 0x606060) ++text_pixels;
            }
        }
        CHECK(text_pixels > 20);
        xui_destroy(ui);
        xui_metal_destroy_texture(image);
        xui_metal_destroy(renderer);
        puts("PASS Metal renderer text, clip, blend, and texture readback");
        return 0;
    }
}
