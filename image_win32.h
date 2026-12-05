#ifndef XUI_IMAGE_WIN32_H
#define XUI_IMAGE_WIN32_H

#include "xui.h"

#ifdef __cplusplus
extern "C" {
#endif

#define XUI_WIN32_MAX_IMAGE_BYTES (20u * 1024u * 1024u)

typedef struct {
    void *data;
    size_t length;
    const char *media_type; /* Borrowed MIME type string. */
} xui_win32_image_data;

typedef struct {
    void *data; /* Premultiplied RGBA8, with pitch bytes per row. */
    size_t length;
    uint32_t width, height, pitch;
} xui_win32_image_pixels;

/* Pass an empty output. Release a successful result with the matching free
 * function. Failures clear the output. Input files and blobs are limited to
 * 20 MiB. The reader accepts PNG and JPEG signatures. The decoder uses WIC
 * for the first frame and can scale down to max_side (zero keeps its size). */
bool xui_win32_read_image_file(const xui_path_char *path, xui_win32_image_data *image);
bool xui_win32_decode_image(const void *data, size_t length, uint32_t max_side, xui_win32_image_pixels *image);
void xui_win32_free_image_data(xui_win32_image_data *image);
void xui_win32_free_image_pixels(xui_win32_image_pixels *image);

/* On the owner UI thread, enable image paste on an attached edit control.
 * Re-enabling preserves pending images. Poll after xui_window_step().
 * Returns an owned PNG on OK, NO_RESULT for an empty queue, or ERROR once
 * for a failed paste. Pending images are freed when the edit is destroyed. */
bool xui_window_win32_enable_image_paste(xui_window *window, xui_widget_id target);
xui_window_result xui_window_win32_take_image_paste(xui_window *window, xui_widget_id target,
    xui_win32_image_data *image);

#ifdef __cplusplus
}
#endif
#endif
