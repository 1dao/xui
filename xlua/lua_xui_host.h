#ifndef XUI_LUA_HOST_H
#define XUI_LUA_HOST_H

#include "layout.h"

typedef struct xui_lua_host xui_lua_host;
typedef void (*xui_lua_control_event)(void *context, xui_widget_id slot, bool submit);

/* The host borrows the UI until it is destroyed. All calls use the UI thread. */
xui_lua_host *xui_lua_host_create(xui_ui *ui, int width, int height, const char *title,
    xui_lua_control_event control_event, void *context);
void xui_lua_host_destroy(xui_lua_host *host);
bool xui_lua_host_closed(const xui_lua_host *host);
bool xui_lua_host_step(xui_lua_host *host, int wait_ms, char *error, size_t capacity);
void xui_lua_host_redraw(xui_lua_host *host);
void xui_lua_host_sync_controls(xui_lua_host *host);
void xui_lua_host_remove_control(xui_lua_host *host, xui_widget_id slot);
bool xui_lua_host_attach_edit(xui_lua_host *host, xui_widget_id slot, const char *text, xui_edit_mode mode);
/* Returns a malloc-owned UTF-8 string, or NULL on failure. */
char *xui_lua_host_get_edit_text(xui_lua_host *host, xui_widget_id slot);
bool xui_lua_host_set_edit_text(xui_lua_host *host, xui_widget_id slot, const char *text);
bool xui_lua_host_attach_choice(xui_lua_host *host, const xui_layout_control *control);
bool xui_lua_host_get_choice(xui_lua_host *host, const xui_layout_control *control, int *value);
bool xui_lua_host_set_choice(xui_lua_host *host, const xui_layout_control *control, int value);

#endif
