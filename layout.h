#ifndef XUI_LAYOUT_H
#define XUI_LAYOUT_H

#include "ui.h"

#ifdef __cplusplus
extern "C" {
#endif

#define XUI_LAYOUT_MAX_BYTES (1024u * 1024u)

typedef struct xui_layout xui_layout;
typedef struct {
    size_t offset; /* Zero-based byte offset for JSON syntax errors, otherwise SIZE_MAX. */
    char message[160];
} xui_layout_error;

typedef enum { XUI_ACTION_DEFAULT, XUI_ACTION_C, XUI_ACTION_LUA } xui_action_source;
typedef enum { XUI_ACTION_CLICK, XUI_ACTION_SELECT, XUI_ACTION_CHANGE, XUI_ACTION_SUBMIT } xui_action_event;

typedef struct {
    xui_action_event type;
    xui_action_source source;
    const char *name;
    xui_widget_id widget;
    const char *node_id;
    const char *node_label;
    const char *id; /* Declared widget ID, when present. */
    const char *text; /* Edit text for change and submit events. */
} xui_layout_event;

typedef struct {
    /* Optional validation at load time. Do not mutate the UI here. */
    bool (*accept)(void *context, xui_action_source source, xui_action_event type, const char *name);
    /* Event data is borrowed for the duration of the call. Copy it before queuing. */
    void (*emit)(void *context, const xui_layout_event *event);
    void *context;
} xui_layout_events;

/* Append one UTF-8 JSON widget tree to a Panel (or XUI_ROOT). The caller
 * retains the source buffer. Failure leaves the UI unchanged. */
xui_layout *xui_layout_load(xui_ui *ui, xui_widget_id parent,
                            const char *json, size_t size, xui_layout_error *error);
/* Like xui_layout_load, with declarative on_click and on_select events.
 * The router is copied. Its context must outlive its widgets. emit runs during
 * native input dispatch and must follow the normal widget callback rules. */
xui_layout *xui_layout_load_events(xui_ui *ui, xui_widget_id parent, const char *json, size_t size,
                                   const xui_layout_events *events, xui_layout_error *error);
xui_widget_id xui_layout_find(const xui_layout *layout, const char *id);
/* The result is borrowed until the layout is freed. */
const char *xui_layout_widget_name(const xui_layout *layout, xui_widget_id widget);
/* Returns XUI_INVALID_WIDGET unless the ID belongs to a declared slot. */
xui_widget_id xui_layout_find_slot(const xui_layout *layout, const char *id);
/* Releases the ID lookup only. Loaded widgets belong to the UI. */
void xui_layout_free(xui_layout *layout);

#ifdef __cplusplus
}
#endif
#endif
