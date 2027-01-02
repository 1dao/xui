#ifndef XUI_H
#define XUI_H

#include "layout.h"
#include "xui_app.h"
#include "utils.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xui_window xui_window;

typedef enum {
    XUI_WINDOW_WIDGET, XUI_WINDOW_RESIZE, XUI_WINDOW_CLOSE,
    XUI_WINDOW_SHORTCUT, XUI_WINDOW_CONTEXT_MENU,
    XUI_WINDOW_FILE_DRAG_ENTER, XUI_WINDOW_FILE_DRAG_LEAVE, XUI_WINDOW_FILE_DROP,
    XUI_WINDOW_CLOSE_REQUEST, XUI_WINDOW_SPLITTER_CHANGE
} xui_window_event_kind;

typedef struct {
    xui_window_event_kind kind;
    xui_layout_event data; /* For file drops, text is one UTF-8 path. */
    xui_rect viewport;    /* Dimensions for resize, logical x/y for pointer-related events. */
} xui_window_event;

typedef enum { XUI_WINDOW_OK, XUI_WINDOW_NO_RESULT, XUI_WINDOW_ERROR } xui_window_result;
typedef enum { XUI_DIALOG_OPEN, XUI_DIALOG_SAVE, XUI_DIALOG_FOLDER } xui_dialog_kind;
typedef struct { const char *title, *directory, *name; } xui_dialog_options;
typedef struct {
    const char *label; /* NULL represents a separator. */
    bool enabled, checked;
} xui_popup_item;
typedef enum { XUI_POPUP_ALIGN_LEFT, XUI_POPUP_ALIGN_RIGHT } xui_popup_alignment;

typedef enum { XUI_STYLE_COLOR, XUI_STYLE_BUTTON, XUI_STYLE_EDIT } xui_layout_style_kind;
typedef struct {
    const char *name;
    xui_layout_style_kind kind;
    union {
        xui_color color;
        xui_button_style button;
        struct { xui_color background, text; } edit;
    } value;
    bool has_radius;       /* Panel or button, including zero to remove rounding. */
    float radius;
    float label_text_size; /* Zero retains the label's current size. */
    float frame_width;     /* Inside frame, panel only. */
    xui_color frame_color;
} xui_layout_style;

#define XUI_FORM_MAX_FIELDS 32u
typedef struct { const char *label, *value; } xui_form_option;
typedef struct {
    const char *label, *value;
    bool password;
    const xui_form_option *options;
    size_t option_count;
    bool color_swatch;       /* Text fields can show a #RRGGBB[AA] swatch. */
    const char *reset_value; /* Value used by the reset button, when provided. */
} xui_form_field;
typedef struct {
    xui_color background, text, heading, outline;
    xui_color button, button_pressed, focus, field;
} xui_form_style;
/* Return NULL to accept or a UTF-8 error message to keep the form open.
 * The values are borrowed during the call. Keep the window alive until show_form returns. */
typedef const char *(*xui_form_submit_fn)(void *context, const char *const *values, size_t count);
typedef struct {
    const char *title, *accept, *cancel, *alternate, *confirm_alternate;
    const xui_form_field *fields;
    size_t field_count;
    xui_form_submit_fn submit;
    void *context;
    xui_form_submit_fn preview;
    const char *apply, *reset;
    bool preview_on_enter;
    const char *detail; /* Optional read-only explanation above the fields. */
    bool default_cancel;
} xui_form;
typedef enum { XUI_FORM_ERROR, XUI_FORM_CANCELLED, XUI_FORM_ACCEPTED, XUI_FORM_ALTERNATE } xui_form_result;

typedef struct {
    xui_split_axis axis;
    float size, first_min, second_min;
} xui_window_splitter;

typedef enum {
    XUI_WINDOW_SCROLL_TOP, XUI_WINDOW_SCROLL_END,
    XUI_WINDOW_SCROLL_PRESERVE, XUI_WINDOW_SCROLL_FOLLOW
} xui_window_scroll_mode;

/* Use the calling UI thread for the entire lifetime (the process main thread
 * on AppKit). step(0) never waits for new messages. Error buffers are optional. */
xui_window *xui_window_open(int width, int height, const char *title);
/* Borrowed HWND / NSWindow and HWND / NSView. Canvas-only widgets return NULL. */
void *xui_window_native_handle(const xui_window *window);
void *xui_window_native_control(const xui_window *window, xui_widget_id id);
/* Logical client sizes. Zero in either maximum dimension means unlimited. */
bool xui_window_set_size_limits(xui_window *window, int min_w, int min_h, int max_w, int max_h);
/* Borrowed HICON on Win32, NSImage on AppKit. */
bool xui_window_set_icon(xui_window *window, void *icon);
/* Native controls accept a UTF-8 family. Canvas widgets use the renderer's family. */
bool xui_window_set_font(xui_window *window, xui_widget_id id, const char *family, float size);
bool xui_window_set_checkbox_colors(xui_window *window, xui_widget_id id, xui_color background, xui_color text);
/* Win32 and AppKit menus and selects. Zero alpha inherits the corresponding tree theme color. */
bool xui_window_set_popup_colors(xui_window *window, xui_color background, xui_color text);
void xui_window_destroy(xui_window *window);
/* Opt in to close requests. Destroy explicitly to accept, ignore to cancel. */
bool xui_window_defer_close(xui_window *window, bool enabled);
bool xui_window_closed(const xui_window *window);
bool xui_window_step(xui_window *window, int wait_ms, char *error, size_t capacity);
/* Strings in the event are borrowed until the next poll on this window or its destruction. */
bool xui_window_poll_event(xui_window *window, xui_window_event *event);
/* Accept file drops inside a visible, enabled widget. XUI_INVALID_WIDGET disables drops. */
bool xui_window_set_file_drop_target(xui_window *window, xui_widget_id id);
bool xui_window_load_layout(xui_window *window, const char *json, size_t length, char *error, size_t capacity);
/* Load a layout from a native path, subject to XUI_LAYOUT_MAX_BYTES. */
bool xui_window_load_layout_file(xui_window *window, const xui_path_char *path, char *error, size_t capacity);
xui_widget_id xui_window_find(const xui_window *window, const char *id);
xui_widget_id xui_window_find_slot(const xui_window *window, const char *id);
bool xui_window_is_slot(const xui_window *window, xui_widget_id id);
/* Normal outer frame in platform desktop coordinates. Save and restore on the same platform. */
typedef struct { int x, y, width, height; bool maximized; } xui_window_placement;
bool xui_window_get_placement(xui_window *window, xui_window_placement *out);
bool xui_window_set_placement(xui_window *window, const xui_window_placement *frame);
bool xui_window_size(const xui_window *window, float *width, float *height);

bool xui_window_bounds(const xui_window *window, xui_widget_id id, xui_rect *bounds);
/* Set parent-relative bounds and replace the widget's declarative anchors. */
bool xui_window_set_bounds(xui_window *window, xui_widget_id id, xui_rect bounds);
bool xui_window_set_layout_insets(xui_window *window, xui_widget_id id, xui_insets insets);
bool xui_window_set_color(xui_window *window, xui_widget_id id, xui_color color);
bool xui_window_set_image_fit(xui_window *window, xui_widget_id id, xui_image_fit fit, bool interactive);
bool xui_window_image_bounds(xui_window *window, xui_widget_id id, xui_rect *out);
bool xui_window_set_image(xui_window *window, xui_widget_id id, xui_texture texture, xui_rect source);
/* NULL restores the window theme for this button. */
bool xui_window_set_button_style(xui_window *window, xui_widget_id id, const xui_button_style *style);
bool xui_window_set_visible(xui_window *window, xui_widget_id id, bool visible);
bool xui_window_set_enabled(xui_window *window, xui_widget_id id, bool enabled);
bool xui_window_is_enabled(const xui_window *window, xui_widget_id id);
bool xui_window_focus(xui_window *window, xui_widget_id id);
bool xui_window_has_focus(const xui_window *window, xui_widget_id id);
bool xui_window_set_focus_enabled(xui_window *window, xui_widget_id id, bool enabled);
/* Widget text is borrowed until it is changed or the window is destroyed. */
const char *xui_window_get_text(const xui_window *window, xui_widget_id id);
bool xui_window_set_text(xui_window *window, xui_widget_id id, const char *text);
bool xui_window_attach_edit(xui_window *window, xui_widget_id slot, const char *text, xui_edit_mode mode);
/* Multiline and read-only edits support auto and hidden vertical scrollbars.
 * Hidden scrollbars still allow scrolling. Options and strings are copied as needed. */
bool xui_window_attach_edit_with_options(xui_window *window, xui_widget_id slot, const char *text,
    xui_edit_mode mode, const xui_edit_options *options);
/* For layouts that already draw their own edit frame. Win32 edits are borderless by default. */
bool xui_window_set_edit_borderless(xui_window *window, xui_widget_id slot, bool borderless);
/* Set the opaque background and text colors of an attached native edit. */
/* Sorted, non-overlapping UTF-8 byte ranges, end exclusive. Pass zero to clear. */
bool xui_window_set_edit_spans(xui_window *window, xui_widget_id slot, const xui_text_color_span *spans, size_t count);
// reload permits resetting the selection and undo history. Otherwise dirty
// optionally restricts clearing and formatting to [start, end) in UTF-8 bytes.
bool xui_window_set_edit_spans_ex(xui_window *window, xui_widget_id slot, const xui_text_color_span *spans, size_t count, bool reload, const xui_text_span *dirty);
bool xui_window_set_edit_colors(xui_window *window, xui_widget_id slot, xui_color background, xui_color text);
/* Release owned text returned by edit, tree, dialog or clipboard calls with xui_window_free_text. */
char *xui_window_get_edit_text(xui_window *window, xui_widget_id slot);
void xui_window_free_text(char *text);
bool xui_window_set_edit_text(xui_window *window, xui_widget_id slot, const char *text);
/* Edit offsets are zero-based UTF-8 byte positions. */
bool xui_window_get_edit_selection(xui_window *window, xui_widget_id slot, size_t *start, size_t *end);
bool xui_window_set_edit_selection(xui_window *window, xui_widget_id slot, size_t start, size_t end);
bool xui_window_replace_selection(xui_window *window, xui_widget_id slot, const char *text);
xui_layout_control_type xui_window_control_type(const xui_window *window, xui_widget_id id);
bool xui_window_get_value(xui_window *window, xui_widget_id id, int *value);
bool xui_window_set_value(xui_window *window, xui_widget_id id, int value);
int xui_window_select_count(xui_window *window, xui_widget_id id);
/* Select indices are one-based; 0 clears selection. */
bool xui_window_set_items(xui_window *window, xui_widget_id id, const char *const *items, size_t count, int selected);

bool xui_window_set_nodes(xui_window *window, xui_widget_id id, const xui_tree_node *nodes, size_t count, bool refresh);
/* Plain UTF-8 rows in a tree. A zero limit keeps all rows. Inputs are copied. */
bool xui_window_set_lines(xui_window *window, xui_widget_id id, const char *const *lines, size_t count,
    xui_window_scroll_mode mode);
bool xui_window_append_lines(xui_window *window, xui_widget_id id, const char *const *lines, size_t count,
    size_t limit, xui_window_scroll_mode mode);
bool xui_window_tree_node_bounds(const xui_window *window, xui_widget_id tree, const char *node, xui_rect *bounds);
bool xui_window_attach_tree_action(xui_window *window, xui_widget_id tree, xui_widget_id button, float right);
bool xui_window_attach_node_action(xui_window *window, xui_widget_id tree, const char *node,
    xui_widget_id button, float right, bool hover_only);
bool xui_window_set_tree_folder_icons(xui_window *window, xui_widget_id id, const char *const *ids, size_t count);
bool xui_window_patch_code_nodes(xui_window *window, xui_widget_id id, const xui_tree_node *nodes, size_t count, const xui_text_style *styles);
bool xui_window_set_rich_nodes(xui_window *window, xui_widget_id id, const xui_tree_node *nodes, size_t count,
    const xui_text_style *styles, xui_window_scroll_mode mode);
bool xui_window_tree_at_end(const xui_window *window, xui_widget_id id);
bool xui_window_get_scroll(const xui_window *window, xui_widget_id id, float *position, float *limit);
bool xui_window_set_scroll(xui_window *window, xui_widget_id id, float position);
bool xui_window_get_tree_selection(const xui_window *window, xui_widget_id id, const char **node, const char **label);
bool xui_window_set_tree_selection(xui_window *window, xui_widget_id id, const char *node);
bool xui_window_read_tree_selection(const xui_window *window, xui_widget_id id, char **text);
/* Opt in to Ctrl+C / Cmd+C on the focused tree and a native Copy menu on
 * right-click over a tree with selected text. The menu tracks until dismissed. */
bool xui_window_set_tree_copy_enabled(xui_window *window, xui_widget_id id, bool enabled);
bool xui_window_get_theme(const xui_window *window, xui_theme *theme);
bool xui_window_set_theme(xui_window *window, const xui_theme *theme);
/* Resolve all layout theme keys before changing styles. Each binding requires
 * one matching name/kind entry. This leaves the base window theme intact. */
bool xui_window_apply_layout_styles(xui_window *window, const xui_layout_style *styles, size_t count,
    char *error, size_t capacity);
/* Windows 11 native frame colors. Alpha is ignored. Pass NULL for a system
 * default. Returns false when unavailable or any attribute fails. */
bool xui_window_set_frame_colors(xui_window *window, const xui_color *caption, const xui_color *text, const xui_color *border);
typedef struct {
    xui_widget_id drag, minimize, maximize, close;
} xui_window_title_bar;
/* Opt in once on Win32 or AppKit after loading the layout. Use an empty drag panel and
 * three distinct buttons reserved for the window commands. */
bool xui_window_set_title_bar(xui_window *window, const xui_window_title_bar *title_bar);

unsigned xui_window_primary_modifier(void);
/* Push an isolated shortcut map. Pop restores the previous map and tries to
 * focus the supplied widget (XUI_INVALID_WIDGET captures current focus). */
bool xui_window_push_shortcuts(xui_window *window, xui_widget_id focus);
bool xui_window_pop_shortcuts(xui_window *window);
/* XUI_INVALID_WIDGET gives window scope. A NULL action removes the binding. */
bool xui_window_set_shortcut(xui_window *window, xui_key key, unsigned modifiers, const char *action, xui_widget_id edit);
bool xui_window_attach_splitter(xui_window *window, xui_widget_id divider, xui_widget_id first,
    xui_widget_id second, const xui_window_splitter *options, float position);
bool xui_window_set_splitter_position(xui_window *window, xui_widget_id divider, float position);
/* Hide the leading pane and divider and give their space to the second pane.
 * Expanding restores the requested divider position, subject to pane limits. */
bool xui_window_set_splitter_collapsed(xui_window *window, xui_widget_id divider, bool collapsed);
/* Modal calls stay on the calling UI thread. Menu indices are one-based. */
xui_window_result xui_window_popup_menu(xui_window *window, xui_point point, const xui_popup_item *items,
    size_t count, size_t *selected);
/* Anchor below the widget's visible bounds. The platform may adjust placement
 * near screen edges. The result uses the same one-based index as popup_menu. */
xui_window_result xui_window_popup_menu_at(xui_window *window, xui_widget_id widget, xui_popup_alignment alignment,
    const xui_popup_item *items, size_t count, size_t *selected);
xui_window_result xui_window_pick_path(xui_window *window, xui_dialog_kind kind,
    const xui_dialog_options *options, char **path, char *error, size_t capacity);
/* Optional Win32 palette. NULL restores colors derived from the window's theme. */
bool xui_window_set_form_style(xui_window *window, const xui_form_style *style);
/* Displays a modal form on the window's UI thread. Supply submit to receive field values. */
/* RGB values are 0xRRGGBB. Empty input restores the field default.
 * On cancellation the callback receives the original colors with save=false. */
typedef struct { const char *label; uint32_t rgb, default_rgb; } xui_palette_field;
typedef const char *(*xui_palette_fn)(void *context, const uint32_t *rgb, size_t count, bool save);
typedef struct {
    const char *title, *accept, *cancel, *apply, *reset, *invalid_color;
    const xui_palette_field *fields;
    size_t count;
    xui_palette_fn update;
    void *context;
} xui_palette_editor;
xui_form_result xui_window_edit_palette(xui_window *window, const xui_palette_editor *editor,
    char *error, size_t capacity);
xui_form_result xui_window_show_form(xui_window *window, const xui_form *form, char *error, size_t capacity);
xui_window_result xui_window_get_clipboard(xui_window *window, char **text);
bool xui_window_set_clipboard(xui_window *window, const char *text);

#ifdef __cplusplus
}
#endif
#endif
