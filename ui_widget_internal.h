#ifndef XUI_UI_WIDGET_INTERNAL_H
#define XUI_UI_WIDGET_INTERNAL_H

#include "ui_internal.h"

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
    xui_text_alignment text_alignment;
    xui_widget_id parent, first_child, last_child, next, previous;
    xui_widget_id paint_focus_target;
    xui_button_style button_style;
    xui_tree_style tree_style;
    bool use_theme;
    bool show_folders;
    bool focus_disabled;
    bool hidden;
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
    xui_rect source;
    xui_layout_rules layout;
    void *layout_event;
} widget;

typedef struct {
    xui_widget_id widget;
    size_t node;
    bool disclosure, scrollbar, text;
    float viewport_height;
} hit;

extern const hit _xui_no_hit;

struct xui_ui {
    widget *widgets;
    size_t count, capacity;
    hit hovered, pressed;
    xui_widget_id focused, captured;
    float scroll_grab;
    xui_theme theme;
};

/* Shared by the core widget dispatcher and the tree implementation. */
bool _xui_pointer_move(xui_ui *ui, xui_point position);
bool _xui_valid_font_size(float size);
xui_widget_id _xui_append_widget(xui_ui *ui, xui_widget_id parent, widget value);
xui_rect _xui_intersect(xui_rect a, xui_rect b);
bool _xui_widget_rect(const xui_ui *ui, xui_widget_id id, xui_rect *bounds, xui_rect *clip);
void _xui_draw_focus(const xui_renderer *renderer, xui_rect bounds, xui_color color);
void _xui_fill_widget(const xui_renderer *renderer, xui_rect bounds, float radius, xui_color color);

bool _xui_valid_tree_style(xui_tree_style style);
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
bool _xui_tree_scroll(xui_ui *ui, hit target, xui_point position, float rows);
unsigned _xui_tree_key(xui_ui *ui, xui_widget_id id, xui_key key, bool repeat);

#endif
