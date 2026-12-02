#ifndef XUI_LUA_HOST_H
#define XUI_LUA_HOST_H

#include "layout.h"

typedef struct xui_lua_host xui_lua_host;
typedef void (*xui_lua_control_event)(void *context, xui_widget_id slot, bool submit);
typedef bool (*xui_lua_shortcut_event)(void *context, const xui_input_event *key, xui_widget_id edit);
typedef void (*xui_lua_layout_update)(void *context);
typedef void (*xui_lua_splitter_drag)(void *context, xui_point point);
typedef void (*xui_lua_context_menu)(void *context, xui_point point);

/* The host borrows the UI until it is destroyed. All calls use the UI thread. */
xui_lua_host *xui_lua_host_create(xui_ui *ui, int width, int height, const char *title,
    xui_lua_control_event control_event, xui_lua_shortcut_event shortcut_event,
    xui_lua_layout_update layout_update, xui_lua_context_menu context_menu, void *context);
void xui_lua_host_destroy(xui_lua_host *host);
bool xui_lua_host_closed(const xui_lua_host *host);
bool xui_lua_host_step(xui_lua_host *host, int wait_ms, char *error, size_t capacity);
void xui_lua_host_redraw(xui_lua_host *host);
xui_text_layout xui_lua_host_text_layout(xui_lua_host *host);
void xui_lua_host_sync_controls(xui_lua_host *host);
void xui_lua_host_remove_control(xui_lua_host *host, xui_widget_id slot);
bool xui_lua_host_attach_edit(xui_lua_host *host, xui_widget_id slot, const char *text, xui_edit_mode mode);
/* Returns a malloc-owned UTF-8 string, or NULL on failure. */
char *xui_lua_host_get_edit_text(xui_lua_host *host, xui_widget_id slot);
bool xui_lua_host_set_edit_text(xui_lua_host *host, xui_widget_id slot, const char *text);
bool xui_lua_host_get_edit_selection(xui_lua_host *host, xui_widget_id slot, size_t *start, size_t *end);
bool xui_lua_host_set_edit_selection(xui_lua_host *host, xui_widget_id slot, size_t start, size_t end);
bool xui_lua_host_replace_edit_selection(xui_lua_host *host, xui_widget_id slot, const char *text);
bool xui_lua_host_focus_edit(xui_lua_host *host, xui_widget_id slot);
xui_widget_id xui_lua_host_focused_edit(xui_lua_host *host);
void xui_lua_host_focus_canvas(xui_lua_host *host);
bool xui_lua_host_attach_splitter(xui_lua_host *host, xui_widget_id divider,
    xui_splitter *state, xui_lua_splitter_drag drag, void *context);
bool xui_lua_host_attach_choice(xui_lua_host *host, const xui_layout_control *control);
bool xui_lua_host_get_choice(xui_lua_host *host, const xui_layout_control *control, int *value);
bool xui_lua_host_set_choice(xui_lua_host *host, const xui_layout_control *control, int value);
int xui_lua_host_select_count(xui_lua_host *host, xui_widget_id slot);
bool xui_lua_host_set_select_items(xui_lua_host *host, xui_widget_id slot,
    const char *const *items, size_t count, int selected);

typedef enum { XUI_HOST_OK, XUI_HOST_NO_RESULT, XUI_HOST_ERROR } xui_lua_host_result;
typedef struct {
    const char *label; /* NULL represents a separator. */
    bool enabled, checked;
} xui_lua_popup_item;
xui_lua_host_result xui_lua_host_popup_menu(xui_lua_host *host, xui_point point,
    const xui_lua_popup_item *items, size_t count, size_t *selected);
typedef enum { XUI_DIALOG_OPEN, XUI_DIALOG_SAVE, XUI_DIALOG_FOLDER } xui_lua_dialog_kind;
typedef struct {
    const char *title;
    const char *directory;
    const char *name;
} xui_lua_dialog_options;

/* Successful paths and clipboard strings are UTF-8 and owned by the caller (free). */
xui_lua_host_result xui_lua_host_pick_path(xui_lua_host *host, xui_lua_dialog_kind kind,
    const xui_lua_dialog_options *options, char **path, char *error, size_t capacity);
xui_lua_host_result xui_lua_host_read_clipboard(xui_lua_host *host, char **text);
bool xui_lua_host_write_clipboard(xui_lua_host *host, const char *text);

#endif
