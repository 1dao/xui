#ifndef XUI_IMAGE_H
#define XUI_IMAGE_H

#include "xui.h"

#ifdef __cplusplus
extern "C" {
#endif

#define XUI_MAX_IMAGE_BYTES (20u * 1024u * 1024u)

typedef struct {
    void *data;
    size_t length;
    const char *media_type; /* Borrowed MIME type string. */
} xui_image_data;

typedef struct {
    void *data; /* Premultiplied RGBA8, with pitch bytes per row. */
    size_t length;
    uint32_t width, height, pitch;
} xui_image_pixels;

/* Caller owns successful outputs. Use the matching free function.
 * Encoded data is limited to 20 MiB. max_side=0 keeps original dimensions. */
bool xui_window_read_image_file(const xui_path_char *path, xui_image_data *image);
bool xui_window_decode_image(const void *data, size_t length, uint32_t max_side, xui_image_pixels *image);
void xui_window_free_image_data(xui_image_data *image);
void xui_window_free_image_pixels(xui_image_pixels *image);

/* Detach from widgets and rich rows before destroying the texture. */
xui_texture xui_window_create_texture(xui_window *window, const void *pixels, size_t length,
    uint32_t width, uint32_t height, uint32_t pitch);
void xui_window_destroy_texture(xui_texture texture);

/* Opt in on a multiline edit. Re-enabling preserves queued PNGs.
 * Poll after step. A failed paste reports ERROR once after queued images. */
bool xui_window_enable_image_paste(xui_window *window, xui_widget_id target);
bool xui_window_enable_image_paste_with_capacity(xui_window *window, xui_widget_id target, unsigned capacity);
xui_window_result xui_window_take_image_paste(xui_window *window, xui_widget_id target, xui_image_data *image);

#ifdef __cplusplus
}
#endif
#endif
