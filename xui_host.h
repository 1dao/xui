#ifndef XUI_HOST_H
#define XUI_HOST_H

#include "xui.h"

typedef struct xui_window_host xui_window_host;
xui_window_host *_xui_window_get_host(const xui_window *window);
void *_xui_host_native(xui_window_host *host, xui_widget_id id);
bool _xui_host_limits(xui_window_host *host, int min_w, int min_h, int max_w, int max_h);
bool _xui_host_icon(xui_window_host *host, void *icon);
bool _xui_host_font(xui_window_host *host, xui_widget_id id, const char *family, float size);
bool _xui_host_checkbox_colors(xui_window_host *host, xui_widget_id id, xui_color background, xui_color text);
typedef void (*xui_window_control_event)(void *context, xui_widget_id slot, bool submit);
typedef bool (*xui_window_shortcut_event)(void *context, const xui_input_event *key, xui_widget_id edit);
typedef void (*xui_window_layout_update)(void *context);
typedef void (*xui_window_splitter_drag)(void *context, xui_point point);
typedef void (*xui_window_context_menu)(void *context, xui_point point);
typedef bool (*xui_window_file_drag)(void *context, xui_point point, bool active);
typedef void (*xui_window_file_drop)(void *context, xui_point point, const char *path);

/* The host borrows the UI until it is destroyed. All calls use the UI thread. */
xui_window_host *_xui_window_host_create(xui_ui *ui, int width, int height, const char *title,
    xui_window_control_event control_event, xui_window_shortcut_event shortcut_event,
    xui_window_layout_update layout_update, xui_window_context_menu context_menu, void *context);
void _xui_window_host_destroy(xui_window_host *host);
void _xui_window_host_defer_close(xui_window_host *host, bool enabled);
bool _xui_window_host_take_close(xui_window_host *host);
bool _xui_window_host_closed(const xui_window_host *host);
bool _xui_window_host_set_file_drop(xui_window_host *host,
    xui_window_file_drag drag, xui_window_file_drop drop);
bool _xui_window_host_step(xui_window_host *host, int wait_ms, char *error, size_t capacity);
void _xui_window_host_redraw(xui_window_host *host);
xui_form_result _xui_window_host_show_form(xui_window_host *host, const xui_form *form,
    const xui_form_style *style, char *error, size_t capacity);
bool _xui_window_host_set_title_bar(xui_window_host *host, const xui_window_title_bar *title_bar);
void _xui_window_host_update_theme(xui_window_host *host);
#ifdef _WIN32
#include <windows.h>
HWND _xui_window_host_win32_edit(xui_window_host *host, xui_widget_id slot);
xui_texture _xui_window_host_win32_create_texture(xui_window_host *host, const void *rgba, size_t length,
    uint32_t width, uint32_t height, uint32_t pitch);
bool _xui_window_host_set_frame_colors(xui_window_host *host, const xui_color *caption,
    const xui_color *text, const xui_color *border);
#endif
xui_text_layout _xui_window_host_text_layout(xui_window_host *host);
void _xui_window_host_sync_controls(xui_window_host *host);
void _xui_window_host_remove_control(xui_window_host *host, xui_widget_id slot);
bool _xui_window_host_edit_borderless(xui_window_host *host, xui_widget_id slot, bool borderless);
bool _xui_window_host_attach_edit(xui_window_host *host, xui_widget_id slot, const char *text,
    xui_edit_mode mode, const xui_edit_options *options);
/* Host ranges use UTF-16 units and single-unit line breaks. */
bool _xui_window_host_set_edit_spans(xui_window_host *host, xui_widget_id slot, const xui_text_color_span *spans, size_t count, bool reload, const xui_text_span *dirty);
bool _xui_window_host_set_edit_colors(xui_window_host *host, xui_widget_id slot, xui_color background, xui_color text);
/* Returns a malloc-owned UTF-8 string, or NULL on failure. */
char *_xui_window_host_get_edit_text(xui_window_host *host, xui_widget_id slot);
bool _xui_window_host_set_edit_text(xui_window_host *host, xui_widget_id slot, const char *text);
bool _xui_window_host_get_edit_selection(xui_window_host *host, xui_widget_id slot, size_t *start, size_t *end);
bool _xui_window_host_set_edit_selection(xui_window_host *host, xui_widget_id slot, size_t start, size_t end);
bool _xui_window_host_replace_edit_selection(xui_window_host *host, xui_widget_id slot, const char *text);
bool _xui_window_host_focus_edit(xui_window_host *host, xui_widget_id slot);
xui_widget_id _xui_window_host_focused_edit(xui_window_host *host);
void _xui_window_host_focus_canvas(xui_window_host *host);
bool _xui_window_host_canvas_focused(xui_window_host *host);
bool _xui_window_host_attach_splitter(xui_window_host *host, xui_widget_id divider,
    xui_splitter *state, xui_window_splitter_drag drag, void *context);
void _xui_window_host_remove_splitter(xui_window_host *host, xui_widget_id divider);
bool _xui_window_host_attach_choice(xui_window_host *host, const xui_layout_control *control);
bool _xui_window_host_get_choice(xui_window_host *host, const xui_layout_control *control, int *value);
bool _xui_window_host_set_choice(xui_window_host *host, const xui_layout_control *control, int value);
int _xui_window_host_select_count(xui_window_host *host, xui_widget_id slot);
bool _xui_window_host_set_select_items(xui_window_host *host, xui_widget_id slot,
    const char *const *items, size_t count, int selected);

xui_window_result _xui_window_host_popup_menu(xui_window_host *host, xui_point point, xui_popup_alignment alignment,
    const xui_rect *anchor, const xui_popup_item *items, size_t count, size_t *selected);

/* Successful paths and clipboard strings are UTF-8 and owned by the caller (free). */
xui_window_result _xui_window_host_pick_path(xui_window_host *host, xui_dialog_kind kind,
    const xui_dialog_options *options, char **path, char *error, size_t capacity);
xui_window_result _xui_window_host_read_clipboard(xui_window_host *host, char **text);
bool _xui_window_host_write_clipboard(xui_window_host *host, const char *text);

#endif
