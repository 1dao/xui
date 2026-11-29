#ifndef XUI_METAL_RENDERER_H
#define XUI_METAL_RENDERER_H

#include "ui.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xui_metal_renderer xui_metal_renderer;

/* device is a borrowed id<MTLDevice>. The renderer retains its own reference. */
xui_metal_renderer *xui_metal_create(void *device);
void xui_metal_destroy(xui_metal_renderer *renderer);

/* encoder is a borrowed id<MTLRenderCommandEncoder> for a single-sample
 * BGRA8Unorm target. The host owns the render pass and presentation and must
 * use a command buffer that retains its encoded resources. */
bool xui_metal_draw(xui_metal_renderer *renderer, const xui_ui *ui, void *encoder,
    float logical_width, float logical_height, uint32_t pixel_width, uint32_t pixel_height);
bool xui_metal_measure_text(const char *text, float size, xui_point *extent);
/* The renderer and its layout must outlive any tree using these callbacks. */
xui_text_layout xui_metal_text_layout(xui_metal_renderer *renderer);

/* Uploads a copy of premultiplied RGBA8 data. Source rects use texture pixels.
 * Detach the texture from all widgets before destroying it. */
xui_texture xui_metal_create_texture(xui_metal_renderer *renderer, const void *pixels,
    size_t byte_count, uint32_t width, uint32_t height, size_t pitch);
void xui_metal_destroy_texture(xui_texture texture);

#ifdef __cplusplus
}
#endif
#endif
