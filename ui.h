#ifndef XUI_UI_H
#define XUI_UI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xui_ui xui_ui;
typedef size_t xui_widget_id;

#define XUI_ROOT ((xui_widget_id)0)
#define XUI_INVALID_WIDGET ((xui_widget_id)-1)

typedef struct { float x, y; } xui_point;
typedef struct { float x, y, width, height; } xui_rect;
typedef struct { float left, top, right, bottom; } xui_insets;
typedef struct { uint8_t r, g, b, a; } xui_color;
/* A renderer-owned texture. Widgets borrow the handle. */
typedef void *xui_texture;

typedef enum { XUI_TEXT_LEADING, XUI_TEXT_CENTER } xui_text_alignment;

/* Callbacks receive UTF-8 strings valid for the duration of the call. */
typedef struct {
    void *context;
    void (*set_clip)(void *context, xui_rect bounds);
    void (*fill_rectangle)(void *context, xui_rect bounds, xui_color color);
    void (*draw_text)(void *context, xui_rect bounds, const char *text, float size,
                      xui_color color, xui_text_alignment alignment);
    /* Optional capabilities. Text extents are in logical coordinates. Source
     * coordinates address texture pixels. */
    bool (*measure_text)(void *context, const char *text, float size, xui_point *extent);
    void (*draw_texture)(void *context, xui_texture texture, xui_rect source, xui_rect bounds);
    void (*fill_rounded_rectangle)(void *context, xui_rect bounds, float radius, xui_color color);
    void (*draw_bold_text)(void *context, xui_rect bounds, const char *text, float size,
                           xui_color color, xui_text_alignment alignment);
    /* Paint only the outline, inside bounds. Width and outer radius use logical coordinates. */
    void (*stroke_rounded_rectangle)(void *context, xui_rect bounds, float radius, float width, xui_color color);
} xui_renderer;

enum { XUI_FOLDER_ICON_WIDTH = 12, XUI_FOLDER_ICON_HEIGHT = 14 };
/* Paint the tree's folder glyph at a logical position. */
void xui_paint_folder_icon(const xui_renderer *renderer, float x, float y);

typedef struct {
    xui_color normal, hover, pressed, text;
    float text_size;
} xui_button_style;

typedef struct {
    xui_color background, hover, selected, text, indicator;
    float row_height, indent, text_size;
    xui_color text_selection; /* Zero alpha selects an automatic text highlight. */
} xui_tree_style;

typedef struct {
    xui_color outline; /* Zero alpha inherits tree.indicator. */
} xui_control_style;

typedef struct {
    xui_button_style button;
    xui_tree_style tree;
    xui_control_style control;
} xui_theme;

/* Supply nodes in preorder, starting at depth zero. IDs are unique within a tree. */
typedef struct {
    const char *id;
    const char *label;
    size_t depth;
    bool expanded;
} xui_tree_node;

typedef void (*xui_click_fn)(void *context);
typedef void (*xui_select_fn)(void *context, const char *id, const char *label);
typedef void (*xui_text_rect_fn)(void *context, xui_rect rect);

/* Text geometry uses logical window coordinates and UTF-8 byte boundaries. */
typedef struct {
    void *context;
    bool (*hit)(void *context, const char *text, float size, xui_rect bounds, xui_point point, size_t *offset);
    bool (*range)(void *context, const char *text, float size, xui_rect bounds, size_t start, size_t end,
                  xui_text_rect_fn emit, void *emit_context);
} xui_text_geometry;

typedef enum {
    XUI_TEXT_PARAGRAPH, XUI_TEXT_HEADING, XUI_TEXT_LIST, XUI_TEXT_QUOTE, XUI_TEXT_RULE, XUI_TEXT_CODE,
    XUI_TEXT_COPY_ACTION /* Empty-label tree row that activates through the select callback. */
} xui_text_block_kind;

/* Half-open UTF-8 byte range in the displayed text. */
typedef struct { size_t start, end; } xui_text_span;

typedef struct {
    xui_text_block_kind kind;
    unsigned heading;
    const char *language;
    const xui_text_span *bold;
    size_t bold_count;
    bool bubble; /* Draw a right-aligned bubble using the tree theme. */
    xui_color foreground, background, caption;
    const struct xui_text_color_span *colors;
    size_t color_count;
    unsigned table_columns; /* Tab-separated cells with equal widths by default. */
    xui_color table_border;
    xui_texture image; /* Borrowed for the lifetime of the installed rows. */
    xui_rect image_source;
    /* A grouped action appears while any row with the same nonzero group is hovered or focused.
       Group zero keeps action rows visible by default. Groups are local to a tree. */
    unsigned action_group;
    /* Optional table_columns - 1 preferred widths in logical pixels.
       The final column fills the remaining space. */
    const float *table_widths;
} xui_text_style;

typedef struct xui_text_color_span {
    xui_text_span range;
    xui_color color;
} xui_text_color_span;

typedef struct {
    float (*height)(void *context, const char *text, float size, float width, const xui_text_style *style);
    void (*draw)(void *context, const char *text, float size, xui_rect bounds, xui_color color,
                 const xui_text_style *style);
    bool (*hit)(void *context, const char *text, float size, xui_rect bounds, xui_point point, size_t *offset,
                const xui_text_style *style);
    bool (*range)(void *context, const char *text, float size, xui_rect bounds, size_t start, size_t end,
                  xui_text_rect_fn emit, void *emit_context, const xui_text_style *style);
} xui_styled_text_layout;

/* Drawing and selection use the same wrapping in logical coordinates. */
typedef struct {
    xui_text_geometry geometry;
    float (*height)(void *context, const char *text, float size, float width);
    void (*draw)(void *context, const char *text, float size, xui_rect bounds, xui_color color);
    float (*width)(void *context, const char *text, float size);
    xui_styled_text_layout styled;
} xui_text_layout;

typedef struct {
    bool (*matches)(const char *id);
    xui_color background, text;
} xui_tree_bubble_style;

xui_button_style xui_default_button_style(void);
xui_tree_style xui_default_tree_style(void);

enum { XUI_SCROLLBAR_GUTTER = 12 };
typedef enum { XUI_SPLIT_X, XUI_SPLIT_Y } xui_split_axis;
typedef struct {
    xui_split_axis axis;
    float hit_size, first_min, second_min;
    float drag_offset;
    bool dragging;
} xui_splitter;

/* Initialize axis, hit size and pane minimums, leaving drag fields zero.
 * Positions and dimensions use logical window coordinates. If both minimums
 * cannot fit, the first pane gets up to its minimum within available space. */
float xui_splitter_clamp(const xui_splitter *splitter, float requested, float available);
/* The hit rectangle is centered on the trailing edge of the first pane. */
xui_rect xui_splitter_bounds(const xui_splitter *splitter, xui_rect first);
bool xui_splitter_hit(xui_rect bounds, xui_point point);
bool xui_splitter_begin(xui_splitter *splitter, xui_rect bounds, xui_point point);
/* Reports the divider coordinate while dragging, even outside the hit
 * rectangle. Subtract the first pane's origin before clamping its size. */
bool xui_splitter_move(const xui_splitter *splitter, xui_point point, float *position);
/* Hosts cancel on release, capture/focus loss or when hiding the divider. */
void xui_splitter_cancel(xui_splitter *splitter);

/* One UI thread owns a context. Pointer handlers may update widgets. Destroy the
 * context outside callbacks. Renderer callbacks must leave the widget tree alone. */
xui_ui *xui_create(xui_color background);
void xui_destroy(xui_ui *ui);

/* Applies to current and future widgets created with a NULL style. The theme
 * is copied. Pass NULL to restore the library defaults. */
bool xui_set_theme(xui_ui *ui, const xui_theme *theme);
xui_theme xui_get_theme(const xui_ui *ui);

/* Bounds are relative to the parent. The UI copies text and node data. A NULL
 * style selects defaults. Creation returns XUI_INVALID_WIDGET on failure. */
xui_widget_id xui_add_panel(xui_ui *ui, xui_widget_id parent, xui_rect bounds, xui_color color);
xui_widget_id xui_add_label(xui_ui *ui, xui_widget_id parent, xui_rect bounds, const char *text,
                            float size, xui_color color);
xui_widget_id xui_add_button(xui_ui *ui, xui_widget_id parent, xui_rect bounds, const char *text,
                             xui_click_fn click, void *context, const xui_button_style *style);
xui_widget_id xui_add_tree(xui_ui *ui, xui_widget_id parent, xui_rect bounds,
                           const xui_tree_node *nodes, size_t count, xui_select_fn select, void *context,
                           const xui_tree_style *style);
/* The texture must remain valid while attached to the widget. A NULL handle
 * clears the image. The image is drawn only by renderers with draw_texture. */
xui_widget_id xui_add_image(xui_ui *ui, xui_widget_id parent, xui_rect bounds,
                            xui_texture texture, xui_rect source);
typedef enum { XUI_IMAGE_STRETCH, XUI_IMAGE_CONTAIN, XUI_IMAGE_COVER } xui_image_fit;
bool xui_set_image_fit(xui_ui *ui, xui_widget_id id, xui_image_fit fit, bool interactive);
bool xui_image_bounds(const xui_ui *ui, xui_widget_id id, xui_rect *out);
bool xui_set_image(xui_ui *ui, xui_widget_id id, xui_texture texture, xui_rect source);
bool xui_set_text(xui_ui *ui, xui_widget_id id, const char *text);
/* Borrowed until the text changes or the UI is destroyed. NULL for non-text widgets. */
const char *xui_get_text(const xui_ui *ui, xui_widget_id id);
/* Updates a panel fill (including XUI_ROOT) or a label's text color. */
bool xui_set_color(xui_ui *ui, xui_widget_id id, xui_color color);
/* Paints the panel fill only while the target has focus. Its children still draw.
 * Pass XUI_INVALID_WIDGET to restore an unconditional fill. */
bool xui_set_panel_focus_target(xui_ui *ui, xui_widget_id panel, xui_widget_id target);
/* Sets the corner radius of a panel, button, or tree row highlight. */
bool xui_set_corner_radius(xui_ui *ui, xui_widget_id id, float radius);
/* Set an inside panel outline. Zero width clears it. */
bool xui_panel_set_frame(xui_ui *ui, xui_widget_id id, float width, xui_color color);
/* Explicit bounds override anchors. Returns false for an item sized by a
 * parent flow. Rules on children still respond to this widget's size. */
bool xui_set_bounds(xui_ui *ui, xui_widget_id id, xui_rect bounds);
/* Add insets to existing anchors, preserving the original layout rules. */
bool xui_set_layout_insets(xui_ui *ui, xui_widget_id id, xui_insets insets);
/* Scrollable panels reserve a scrollbar gutter on the right. Their content
 * extends to the furthest visible child's bottom edge, plus any flow padding. */
bool xui_panel_set_scrollable(xui_ui *ui, xui_widget_id id, bool enabled);
bool xui_panel_get_scroll(const xui_ui *ui, xui_widget_id id, float *position, float *limit);
bool xui_panel_set_scroll(xui_ui *ui, xui_widget_id id, float position);
/* Hidden widgets retain their rules and leave their parent's flow while hidden.
 * Hiding a container also hides its children. */
bool xui_set_visible(xui_ui *ui, xui_widget_id id, bool visible);
/* A disabled widget and its descendants stay visible but cannot receive input. */
bool xui_set_enabled(xui_ui *ui, xui_widget_id id, bool enabled);
bool xui_is_enabled(const xui_ui *ui, xui_widget_id id);
/* Returns the unclipped rectangle in logical window coordinates, even when hidden. */
bool xui_get_bounds(const xui_ui *ui, xui_widget_id id, xui_rect *bounds);
/* Window coordinates, excluding the scrollbar. NULL node queries the selection. */
bool xui_tree_node_bounds(const xui_ui *ui, xui_widget_id tree, const char *node, xui_rect *bounds);
/* Anchor a later sibling button to the selected row. Pass XUI_INVALID_WIDGET to detach. */
bool xui_attach_tree_action(xui_ui *ui, xui_widget_id tree, xui_widget_id button, float right);
/* Bind to a stable node ID, optionally visible only on row hover or button focus. */
bool xui_attach_node_action(xui_ui *ui, xui_widget_id tree, const char *node, xui_widget_id button,
                            float right, bool hover_only);
/* Returns the visible, clipped rectangle in logical window coordinates. */
bool xui_get_visible_bounds(const xui_ui *ui, xui_widget_id id, xui_rect *bounds);
bool xui_set_button_callback(xui_ui *ui, xui_widget_id id, xui_click_fn click, void *context);
bool xui_set_tree_callback(xui_ui *ui, xui_widget_id id, xui_select_fn select, void *context);
/* Preserve scroll during a scrollbar or text selection drag. */
bool xui_set_tree_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                        bool scroll_to_end);
/* Refresh preserves expansion and scroll. A NULL selection clears the selection. */
bool xui_refresh_tree_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                            const char *selection);
/* Borrowed row ID and label until the nodes change. Both are NULL when no row is selected. */
bool xui_tree_get_selection(const xui_ui *ui, xui_widget_id id, const char **node_id, const char **label);
/* Select by ID without invoking the callback or scrolling. NULL clears selection. */
bool xui_tree_set_selection(xui_ui *ui, xui_widget_id id, const char *node_id);
/* True when the tree has reached its scroll limit or has no overflow. */
bool xui_tree_at_end(const xui_ui *ui, xui_widget_id id);
/* Vertical position and limit in logical units. A hidden tree has no viewport. */
bool xui_tree_get_scroll(const xui_ui *ui, xui_widget_id id, float *position, float *limit);
bool xui_tree_set_scroll(xui_ui *ui, xui_widget_id id, float position);
/* Enables text selection for flat tree rows. Pass NULL to disable it. */
bool xui_tree_set_text_geometry(xui_ui *ui, xui_widget_id id, const xui_text_geometry *geometry);
/* Enables width-dependent wrapping. Pass NULL to restore single-line rows. */
bool xui_tree_set_text_layout(xui_ui *ui, xui_widget_id id, const xui_text_layout *layout);
/* Replaces rows and copies the optional style for each row. */
bool xui_set_tree_styled_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                               const xui_text_style *styles, bool preserve_scroll, bool scroll_to_end);
/* Matched rows use right-aligned bubbles with a wrapping text layout. NULL disables the style. */
bool xui_tree_set_bubble_style(xui_ui *ui, xui_widget_id id, const xui_tree_bubble_style *style);
/* A transparent color restores the default code block background. */
bool xui_tree_set_code_background(xui_ui *ui, xui_widget_id id, xui_color color);
/* A continued row joins the preceding row without a newline. */
bool xui_tree_set_continued_rows(xui_ui *ui, xui_widget_id id, const bool *continued, size_t count);
void xui_tree_clear_text_selection(xui_ui *ui, xui_widget_id id);
bool xui_tree_expand_all(xui_ui *ui, xui_widget_id id, bool expanded);
/* Draw groups with folder indicators and direct-child counts. */
bool xui_tree_show_folders(xui_ui *ui, xui_widget_id id, bool show);
/* Replace the explicit folder icons, including on rows without children. */
bool xui_tree_set_folder_icons(xui_ui *ui, xui_widget_id id, const char *const *ids, size_t count);
/* Returns the required buffer size including NUL, or zero without a selection.
 * A NULL or undersized buffer is left untouched. */
size_t xui_tree_copy_text(const xui_ui *ui, xui_widget_id id, char *buffer, size_t capacity);
/* Read selected UTF-8 text. An empty selection succeeds with *text set to
 * NULL. The caller frees a non-NULL result with free(). */
bool xui_tree_read_selection(const xui_ui *ui, xui_widget_id id, char **text);
void xui_resize(xui_ui *ui, float width, float height);
void xui_draw(const xui_ui *ui, const xui_renderer *renderer);
bool xui_measure_text(const xui_renderer *renderer, const char *text, float size, xui_point *extent);

typedef enum {
    XUI_INPUT_POINTER_MOVE, XUI_INPUT_POINTER_LEAVE, XUI_INPUT_POINTER_DOWN, XUI_INPUT_POINTER_UP,
    XUI_INPUT_POINTER_CANCEL, XUI_INPUT_SCROLL, XUI_INPUT_KEY_DOWN, XUI_INPUT_KEY_UP,
    XUI_INPUT_TEXT, XUI_INPUT_FOCUS_LOST, XUI_INPUT_POINTER_DOUBLE_CLICK
} xui_input_type;

typedef enum {
    XUI_POINTER_PRIMARY, XUI_POINTER_SECONDARY, XUI_POINTER_MIDDLE, XUI_POINTER_BACK, XUI_POINTER_FORWARD
} xui_pointer_button;

typedef enum {
    XUI_KEY_UNKNOWN = 0,
    XUI_KEY_0 = 48, XUI_KEY_1, XUI_KEY_2, XUI_KEY_3, XUI_KEY_4,
    XUI_KEY_5, XUI_KEY_6, XUI_KEY_7, XUI_KEY_8, XUI_KEY_9,
    XUI_KEY_A = 65, XUI_KEY_B, XUI_KEY_C, XUI_KEY_D, XUI_KEY_E, XUI_KEY_F, XUI_KEY_G,
    XUI_KEY_H, XUI_KEY_I, XUI_KEY_J, XUI_KEY_K, XUI_KEY_L, XUI_KEY_M, XUI_KEY_N, XUI_KEY_O,
    XUI_KEY_P, XUI_KEY_Q, XUI_KEY_R, XUI_KEY_S, XUI_KEY_T, XUI_KEY_U, XUI_KEY_V, XUI_KEY_W,
    XUI_KEY_X, XUI_KEY_Y, XUI_KEY_Z,
    XUI_KEY_TAB = 128, XUI_KEY_ENTER, XUI_KEY_ESCAPE, XUI_KEY_SPACE, XUI_KEY_BACKSPACE, XUI_KEY_DELETE,
    XUI_KEY_LEFT, XUI_KEY_RIGHT, XUI_KEY_UP, XUI_KEY_DOWN, XUI_KEY_HOME, XUI_KEY_END,
    XUI_KEY_PAGE_UP, XUI_KEY_PAGE_DOWN, XUI_KEY_INSERT, XUI_KEY_SHIFT, XUI_KEY_CONTROL, XUI_KEY_ALT, XUI_KEY_SUPER,
    XUI_KEY_F1, XUI_KEY_F2, XUI_KEY_F3, XUI_KEY_F4, XUI_KEY_F5, XUI_KEY_F6,
    XUI_KEY_F7, XUI_KEY_F8, XUI_KEY_F9, XUI_KEY_F10, XUI_KEY_F11, XUI_KEY_F12
} xui_key;

enum { XUI_MOD_SHIFT = 1, XUI_MOD_CONTROL = 2, XUI_MOD_ALT = 4, XUI_MOD_SUPER = 8 };
/* Reposition native controls when input scrolls a panel's children. */
enum { XUI_INPUT_HANDLED = 1, XUI_INPUT_REDRAW = 2, XUI_INPUT_CAPTURE = 4, XUI_INPUT_LAYOUT = 8 };

/* Pointer positions are logical window coordinates. Positive scroll rows move
 * toward the bottom or right. Text is committed UTF-8, borrowed during dispatch. */
typedef struct {
    xui_input_type type;
    unsigned modifiers;
    union {
        struct { xui_point position; xui_pointer_button button; } pointer;
        struct { xui_point position; float x, y; } scroll;
        struct { xui_key code; bool repeat; } key;
        const char *text;
    } data;
} xui_input_event;

typedef struct {
    xui_key key;
    unsigned modifiers;
    xui_click_fn invoke;
    void *context;
} xui_button_action;

void xui_invoke_button_action(const xui_button_action *action);
/* Call before translating native text input. An exact key-down match is
 * consumed even when disabled or repeated, but only an enabled first press
 * invokes the action. Hosts should leave IME composition keys to the editor. */
bool xui_dispatch_button_shortcut(const xui_button_action *action, const xui_input_event *event, bool enabled);

typedef bool (*xui_input_fn)(void *context, const xui_input_event *event);

/* Handlers get key and text events for the focused widget, plus move, button
 * and scroll events at the hit target. While the primary button is captured,
 * move, primary up and cancel go to the press owner. Up reports the actual release position.
 * Returning true skips the default action. Handling primary down captures
 * the pointer and suppresses the default click. */
bool xui_set_input_handler(xui_ui *ui, xui_widget_id id, xui_input_fn handler, void *context);
/* Opt out of focus and Tab navigation while keeping pointer interaction. */
bool xui_set_focus_enabled(xui_ui *ui, xui_widget_id id, bool enabled);
/* Pass XUI_INVALID_WIDGET to clear focus. Tab follows widget creation order. */
bool xui_focus(xui_ui *ui, xui_widget_id id);
xui_widget_id xui_focused_widget(const xui_ui *ui);
/* Returns a bitmask of XUI_INPUT_* flags. On CAPTURE, the host should keep
 * forwarding pointer events until primary release, cancellation, or focus
 * loss. Dispatch POINTER_CANCEL if the host cannot acquire capture. */
unsigned xui_dispatch_input(xui_ui *ui, const xui_input_event *event);

#ifdef __cplusplus
}
#endif
#endif
