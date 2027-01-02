#ifndef XUI_UI_INL
#define XUI_UI_INL

#include "ui.h"



/* Layout rules and loader operations */

enum {
    XUI_LAYOUT_LEFT = 1, XUI_LAYOUT_TOP = 2, XUI_LAYOUT_RIGHT = 4, XUI_LAYOUT_BOTTOM = 8
};

typedef struct {
    unsigned edges;
    float left, top, right, bottom, width, height;
} xui_layout_rules;

typedef enum { XUI_FLOW_NONE, XUI_FLOW_ROW, XUI_FLOW_COLUMN } xui_flow_axis;

typedef struct {
    xui_flow_axis axis;
    float padding, gap;
} xui_flow_layout;

/* Layout loaders may roll back the unexposed tail of an in-progress load. */
size_t _xui_widget_checkpoint(const xui_ui *ui);
void _xui_rollback_widgets(xui_ui *ui, size_t checkpoint);
void _xui_apply_layout_rules(xui_ui *ui, xui_widget_id id, xui_layout_rules rules);
void _xui_apply_flow_layout(xui_ui *ui, xui_widget_id id, xui_flow_layout flow);
/* Takes ownership of one malloc allocation for a newly loaded widget. */
void _xui_own_layout_event(xui_ui *ui, xui_widget_id id, void *binding);

bool _xui_set_label_alignment(xui_ui *ui, xui_widget_id id, xui_text_alignment alignment);



void _xui_set_label_bold(xui_ui *ui, xui_widget_id id, bool bold);

/* Widget and UI state */

#define NONE XUI_INVALID_WIDGET

typedef struct tree_data tree_data;

typedef enum { PANEL, LABEL, BUTTON, TREE, IMAGE } widget_kind;

typedef struct {
    widget_kind kind;
    xui_rect bounds;
    xui_color color;
    char *text;
    float text_size;
    float corner_radius;
    float frame_width;
    xui_color frame_color;
    xui_color native_background, native_text;
    float font_size;
    float row_height;
    bool ellipsis;
    xui_widget_id action_tree;
    char *action_node;
    bool action_hover;
    float action_inset;
    xui_text_alignment text_alignment;
    xui_widget_id parent, first_child, last_child, next, previous;
    xui_widget_id paint_focus_target;
    xui_button_style button_style;
    xui_tree_style tree_style;
    bool bold;
    bool use_theme;
    bool show_folders;
    bool focus_disabled;
    bool tree_copy_enabled;
    bool tree_rows_only;
    bool hidden;
    bool disabled;
    bool scroll_panel;
    float panel_scroll;
    xui_click_fn click;
    xui_select_fn select;
    void *context;
    xui_input_fn input;
    void *input_context;
    tree_data *tree;
    xui_text_layout text_layout;
    xui_tree_bubble_style bubbles;
    xui_color code_background;
    xui_texture texture;
    xui_image_fit fit;
    bool interactive;
    float zoom;
    xui_point pan, drag;
    xui_rect source;
    xui_layout_rules layout;
    xui_insets insets;
    xui_flow_layout flow;
    float grow;
    bool flow_item;
    void *layout_event;
} widget;

typedef struct {
    xui_widget_id widget;
    size_t node;
    bool disclosure, scrollbar, text;
    float viewport_height;
    unsigned action_group;
} hit;

extern const hit _xui_no_hit;

struct xui_ui {
    widget *widgets;
    size_t count, capacity;
    hit hovered, pressed;
    xui_widget_id focused, captured;
    float scroll_grab;
    size_t scroll_version;
    xui_theme theme;
};



/* Core helpers shared by widget implementations */

bool _xui_pointer_move(xui_ui *ui, xui_point position);
xui_color _xui_control_outline(const xui_theme *theme);
xui_color _xui_native_background(const xui_ui *ui, xui_color override);
hit _xui_hit_at(const xui_ui *ui, xui_point position);
const char *_xui_tree_hit_id(const xui_ui *ui, hit target);
bool _xui_valid_font_size(float size);
xui_widget_id _xui_append_widget(xui_ui *ui, xui_widget_id parent, widget value);
xui_rect _xui_intersect(xui_rect a, xui_rect b);
bool _xui_widget_rect(const xui_ui *ui, xui_widget_id id, xui_rect *bounds, xui_rect *clip);
void _xui_draw_focus(const xui_renderer *renderer, xui_rect bounds, xui_color color);
void _xui_draw_rounded_focus(const xui_renderer *renderer, xui_rect bounds, float radius, xui_color color);
void _xui_fill_widget(const xui_renderer *renderer, xui_rect bounds, float radius, xui_color color);

/* The gutter is in logical coordinates. The thumb is empty without overflow. */
xui_rect _xui_vertical_scrollbar_thumb(xui_rect gutter, float content, float viewport, float offset);



/* Tree widget lifecycle, drawing and input */

bool _xui_valid_tree_style(xui_tree_style style);
void _xui_update_tree_style(xui_ui *ui, widget *item);
bool _xui_tree_patch_code(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count, const xui_text_style *styles);
bool _xui_tree_lines(xui_ui *ui, xui_widget_id id, const char *const *lines, size_t count,
                     bool append, size_t limit, bool end, bool preserve);
bool _xui_tree_action_bounds(const xui_ui *ui, const widget *button, xui_rect *bounds);
bool _xui_tree_action_target(const xui_ui *ui, const widget *button, const char **node, const char **label);
void _xui_release_tree(tree_data *tree);
void _xui_draw_tree(const xui_ui *ui, xui_widget_id id, const xui_renderer *renderer, xui_rect bounds, xui_rect clip);
hit _xui_hit_test_tree(const xui_ui *ui, xui_widget_id id, const widget *value,
                     xui_point position, xui_rect bounds, xui_rect clip);
bool _xui_drag_text(xui_ui *ui, xui_point position);
bool _xui_drag_scrollbar(xui_ui *ui, float y);
void _xui_tree_press_row(xui_ui *ui, xui_point position);
void _xui_tree_press_scrollbar(xui_ui *ui, xui_point position);
void _xui_activate_tree(xui_ui *ui, widget *value, hit target, xui_point position);
bool _xui_tree_double_click(xui_ui *ui, hit target, xui_point position);
bool _xui_tree_scroll(xui_ui *ui, hit target, float rows);
unsigned _xui_tree_key(xui_ui *ui, xui_widget_id id, xui_key key, bool repeat);

#endif
