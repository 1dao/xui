#ifndef XUI_LAYOUT_H
#define XUI_LAYOUT_H

#include "ui.h"
#include "utils.h"
#include "json.h"

#ifdef __cplusplus
extern "C" {
#endif

#define XUI_LAYOUT_MAX_BYTES (1024u * 1024u)
#define XUI_LAYOUT_MAX_SELECT_ITEMS 4096u

/* Caller owns the document. Metadata is borrowed. Serialize concurrent edits in the host. */
json_doc *xui_layout_read_document(const xui_path_char *path);
json_val *xui_layout_metadata(json_val *root, const char *name);
bool xui_layout_write_metadata(const xui_path_char *path, json_val *root, const char *name, json_val *value);
/* Shallow object copy for serialization only. Free out->as.object.members after use.
 * Object, key and value remain borrowed. */
bool xui_layout_overlay(json_val *out, json_val *object, json_val *key, json_val *value);

typedef struct xui_layout xui_layout;
typedef enum {
    XUI_LAYOUT_CONTROL_NONE, XUI_LAYOUT_CONTROL_EDIT, XUI_LAYOUT_CONTROL_CHECKBOX, XUI_LAYOUT_CONTROL_SELECT,
} xui_layout_control_type;
typedef enum { XUI_EDIT_SINGLE_LINE, XUI_EDIT_MULTILINE, XUI_EDIT_READ_ONLY } xui_edit_mode;
typedef enum { XUI_EDIT_SCROLLBAR_DEFAULT, XUI_EDIT_SCROLLBAR_AUTO, XUI_EDIT_SCROLLBAR_HIDDEN } xui_edit_scrollbar;
typedef struct {
    const char *placeholder; /* Optional single-line UTF-8 cue for an empty editable control. */
    xui_edit_scrollbar scrollbar;
    bool borderless; /* Suppress the native border and focus ring inside a styled panel. */
    bool color_spans; /* Opt in to native multiline syntax coloring. */
} xui_edit_options;

/* Native control declarations are borrowed from the layout. The host owns the controls. */
typedef struct {
    xui_layout_control_type type;
    xui_widget_id widget;
    const char *id;
    const char *text;
    xui_edit_mode mode;
    const char **items;
    size_t item_count;
    int value; /* Checkbox 0/1, select one-based or 0 for no selection. */
    xui_edit_options edit_options;
    const char *font_family;
    float font_size;
} xui_layout_control;
typedef struct {
    const char *id, *first, *second;
    xui_widget_id divider;
    xui_split_axis axis;
    float size, first_min, second_min, position;
} xui_layout_splitter;
typedef struct {
    const char *drag, *minimize, *maximize, *close;
} xui_layout_title_bar;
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
    xui_layout_control_type value_type;
    int value;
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
const xui_layout_control *xui_layout_find_control(const xui_layout *layout, const char *id);
/* Enumerates layout entries. Entries with no native control may return NULL. */
size_t xui_layout_widget_count(const xui_layout *layout);
const xui_layout_control *xui_layout_control_at(const xui_layout *layout, size_t index);
/* Borrowed native window declarations. Entries without a splitter return NULL. */
const xui_layout_splitter *xui_layout_splitter_at(const xui_layout *layout, size_t index);
const xui_layout_title_bar *xui_layout_get_title_bar(const xui_layout *layout);
/* Return the optional theme key for the enumerated widget. */
const char *xui_layout_theme_at(const xui_layout *layout, size_t index, xui_widget_id *widget);
/* Returns XUI_INVALID_WIDGET unless the ID belongs to a slot or native edit. */
xui_widget_id xui_layout_find_slot(const xui_layout *layout, const char *id);
/* Releases the ID lookup only. Loaded widgets belong to the UI. */
void xui_layout_free(xui_layout *layout);

#ifdef __cplusplus
}
#endif
#endif
