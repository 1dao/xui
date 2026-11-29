#include "ui_internal.h"
#include <stdio.h>

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NONE XUI_INVALID_WIDGET

/* Shared widget state and helpers */

void xui_paint_folder_icon(const xui_renderer *renderer, float x, float y)
{
    const xui_color edge = {180, 117, 29, 255};
    const xui_color fill = {244, 184, 72, 255};
    const xui_rect tab = {x, y, 7, 4};
    const xui_rect body = {x, y + 3, XUI_FOLDER_ICON_WIDTH, 11};
    const xui_rect face = {x + 1, y + 4, XUI_FOLDER_ICON_WIDTH - 2, 9};
    renderer->fill_rectangle(renderer->context, tab, edge);
    renderer->fill_rectangle(renderer->context, body, edge);
    renderer->fill_rectangle(renderer->context, face, fill);
}

typedef struct {
    char *id, *label;
    xui_text_style style;
    size_t depth, subtree_end;
    float text_height, bubble_width, row_end;
    bool expanded, continued;
} tree_node;

typedef struct { size_t row, offset; } text_mark;
typedef struct { text_mark anchor, caret; } text_selection;

typedef struct {
    tree_node *nodes;
    tree_node **by_id;
    size_t *visible;
    size_t count, visible_count, selected, keyboard, references;
    float scroll;
    float layout_width, row_height, text_size, indent;
    bool layout_ready;
    text_selection selection;
} tree_data;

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

static const hit no_hit = {.widget = NONE, .node = NONE};

struct xui_ui {
    widget *widgets;
    size_t count, capacity;
    hit hovered, pressed;
    xui_widget_id focused, captured;
    float scroll_grab;
    xui_theme theme;
};

static void release_tree(tree_data *tree);
static bool valid_tree_style(xui_tree_style style);

static char *copy_text(const char *text)
{
    if (!text) return NULL;
    const size_t size = strlen(text) + 1;
    char *copy = malloc(size);
    if (copy) memcpy(copy, text, size);
    return copy;
}

static bool valid_bounds(xui_rect rect)
{
    return isfinite(rect.x) && isfinite(rect.y) && isfinite(rect.width) && isfinite(rect.height);
}

static bool valid_font_size(float size) { return isfinite(size) && size > 0; }

static xui_widget_id append_widget(xui_ui *ui, xui_widget_id parent, widget value)
{
    if (!ui || !valid_bounds(value.bounds) ||
        (parent != NONE && (parent >= ui->count || ui->widgets[parent].kind != PANEL))) return NONE;

    if (ui->count == ui->capacity) {
        if (ui->capacity > SIZE_MAX / 2 / sizeof(widget)) return NONE;
        const size_t capacity = ui->capacity ? ui->capacity * 2 : 8;
        widget *items = realloc(ui->widgets, capacity * sizeof(*items));
        if (!items) return NONE;
        ui->widgets = items;
        ui->capacity = capacity;
    }

    const xui_widget_id id = ui->count++;
    value.parent = parent;
    value.first_child = value.last_child = value.previous = value.next = NONE;
    if (parent != NONE) {
        widget *container = &ui->widgets[parent];
        value.previous = container->last_child;
        if (value.previous == NONE) container->first_child = id;
        else ui->widgets[value.previous].next = id;
        container->last_child = id;
    }
    ui->widgets[id] = value;
    return id;
}

static xui_widget_id add_text_widget(xui_ui *ui, xui_widget_id parent, const char *text, widget value)
{
    if (parent == NONE || !valid_font_size(value.text_size)) return NONE;
    value.text = copy_text(text);
    if (!value.text) return NONE;
    const xui_widget_id id = append_widget(ui, parent, value);
    if (id == NONE) free(value.text);
    return id;
}

bool xui_set_text(xui_ui *ui, xui_widget_id id, const char *text)
{
    if (!ui || id >= ui->count || !ui->widgets[id].text) return false;
    char *replacement = copy_text(text);
    if (!replacement) return false;
    free(ui->widgets[id].text);
    ui->widgets[id].text = replacement;
    return true;
}

bool xui_set_color(xui_ui *ui, xui_widget_id id, xui_color color)
{
    if (!ui || id >= ui->count) return false;
    widget *value = &ui->widgets[id];
    if (value->kind != PANEL && value->kind != LABEL) return false;
    value->color = color;
    return true;
}

bool xui_set_corner_radius(xui_ui *ui, xui_widget_id id, float radius)
{
    if (!ui || id >= ui->count || !isfinite(radius) || radius < 0) return false;
    widget *value = &ui->widgets[id];
    if (value->kind != PANEL && value->kind != BUTTON && value->kind != TREE) return false;
    value->corner_radius = radius;
    return true;
}

static void update_bounds(xui_ui *ui, xui_widget_id id, xui_rect bounds);

static void place_anchored_widget(xui_ui *ui, xui_widget_id id)
{
    const widget *value = &ui->widgets[id];
    const xui_layout_rules rules = value->layout;
    const xui_rect parent = ui->widgets[value->parent].bounds;
    xui_rect bounds = {rules.left, rules.top, rules.width, rules.height};
    if (rules.edges & XUI_LAYOUT_RIGHT) {
        const float end = fmaxf(0, parent.width) - rules.right;
        if (rules.edges & XUI_LAYOUT_LEFT) bounds.width = fmaxf(0, end - bounds.x);
        else bounds.x = end - bounds.width;
    }
    if (rules.edges & XUI_LAYOUT_BOTTOM) {
        const float end = fmaxf(0, parent.height) - rules.bottom;
        if (rules.edges & XUI_LAYOUT_TOP) bounds.height = fmaxf(0, end - bounds.y);
        else bounds.y = end - bounds.height;
    }
    update_bounds(ui, id, bounds);
}

static void update_bounds(xui_ui *ui, xui_widget_id id, xui_rect bounds)
{
    widget *value = &ui->widgets[id];
    const bool resized = value->bounds.width != bounds.width || value->bounds.height != bounds.height;
    value->bounds = bounds;
    if (!resized) return;
    for (xui_widget_id child = value->first_child; child != NONE; child = ui->widgets[child].next) {
        if (ui->widgets[child].layout.edges) place_anchored_widget(ui, child);
    }
}

void xui_apply_layout_rules(xui_ui *ui, xui_widget_id id, xui_layout_rules rules)
{
    ui->widgets[id].layout = rules;
    place_anchored_widget(ui, id);
}

bool xui_set_bounds(xui_ui *ui, xui_widget_id id, xui_rect bounds)
{
    if (!ui || id >= ui->count || !valid_bounds(bounds)) return false;
    ui->widgets[id].layout.edges = 0;
    update_bounds(ui, id, bounds);
    return true;
}

static bool within_widget(const xui_ui *ui, xui_widget_id id, xui_widget_id ancestor)
{
    for (; id != NONE; id = ui->widgets[id].parent) {
        if (id == ancestor) return true;
    }
    return false;
}

bool xui_set_visible(xui_ui *ui, xui_widget_id id, bool visible)
{
    if (!ui || id >= ui->count) return false;
    if (ui->widgets[id].hidden == !visible) return true;
    ui->widgets[id].hidden = !visible;
    if (!visible) {
        if (within_widget(ui, ui->focused, id)) ui->focused = NONE;
        if (within_widget(ui, ui->hovered.widget, id)) ui->hovered = no_hit;
        if (within_widget(ui, ui->captured, id) || within_widget(ui, ui->pressed.widget, id))
            xui_cancel_pointer(ui);
    }
    return true;
}

void xui_resize(xui_ui *ui, float width, float height)
{
    xui_set_bounds(ui, XUI_ROOT, (xui_rect){0, 0, width, height});
}

static xui_rect translate(xui_rect local, xui_rect parent)
{
    local.x += parent.x;
    local.y += parent.y;
    return local;
}

static xui_rect intersect(xui_rect a, xui_rect b)
{
    const float left = fmaxf(a.x, b.x), top = fmaxf(a.y, b.y);
    const float right = fminf(a.x + a.width, b.x + b.width);
    const float bottom = fminf(a.y + a.height, b.y + b.height);
    return (xui_rect){left, top, right - left, bottom - top};
}

static bool widget_rect(const xui_ui *ui, xui_widget_id id, xui_rect *bounds, xui_rect *clip)
{
    const widget *value = &ui->widgets[id];
    if (value->hidden) return false;
    if (id == XUI_ROOT) {
        *bounds = *clip = value->bounds;
    } else {
        if (!widget_rect(ui, value->parent, bounds, clip)) return false;
        *bounds = translate(value->bounds, *bounds);
        *clip = intersect(*bounds, *clip);
    }
    return clip->width > 0 && clip->height > 0;
}

bool xui_get_bounds(const xui_ui *ui, xui_widget_id id, xui_rect *bounds)
{
    if (!ui || id >= ui->count || !bounds) return false;
    *bounds = ui->widgets[id].bounds;
    for (id = ui->widgets[id].parent; id != NONE; id = ui->widgets[id].parent)
        *bounds = translate(*bounds, ui->widgets[id].bounds);
    return true;
}

bool xui_get_visible_bounds(const xui_ui *ui, xui_widget_id id, xui_rect *bounds)
{
    if (!bounds) return false;
    *bounds = (xui_rect){0};
    xui_rect window, clip;
    if (!ui || id >= ui->count || !widget_rect(ui, id, &window, &clip)) return false;
    *bounds = clip;
    return true;
}

xui_rect xui_vertical_scrollbar_thumb(xui_rect gutter, float content, float viewport, float offset)
{
    const float limit = content - viewport;
    if (!(limit > 0 && viewport > 0 && gutter.height > 0)) return (xui_rect){0};
    const float height = fmaxf(fminf(gutter.height, 14), gutter.height * (viewport / content));
    const float fraction = fminf(1, fmaxf(0, offset / limit));
    return (xui_rect){gutter.x + gutter.width - 7, gutter.y + (gutter.height - height) * fraction, 3, height};
}

float xui_splitter_clamp(const xui_splitter *splitter, float requested, float available)
{
    const float total = fmaxf(0, available);
    const float first_min = fminf(total, fmaxf(0, splitter->first_min));
    const float first_max = fmaxf(first_min, total - fmaxf(0, splitter->second_min));
    return fmaxf(first_min, fminf(requested, first_max));
}

xui_rect xui_splitter_bounds(const xui_splitter *splitter, xui_rect first)
{
    if (!(first.width > 0 && first.height > 0 && splitter->hit_size > 0)) return (xui_rect){0};
    const float size = splitter->hit_size;
    if (splitter->axis == XUI_SPLIT_Y) {
        return (xui_rect){first.x, first.y + first.height - size / 2, first.width, size};
    }
    return (xui_rect){first.x + first.width - size / 2, first.y, size, first.height};
}

bool xui_splitter_hit(xui_rect bounds, xui_point point)
{
    return point.x >= bounds.x && point.x < bounds.x + bounds.width &&
        point.y >= bounds.y && point.y < bounds.y + bounds.height;
}

bool xui_splitter_begin(xui_splitter *splitter, xui_rect bounds, xui_point point)
{
    if (splitter->dragging || !xui_splitter_hit(bounds, point)) return false;
    splitter->drag_offset = splitter->axis == XUI_SPLIT_Y ?
        point.y - (bounds.y + bounds.height / 2) : point.x - (bounds.x + bounds.width / 2);
    splitter->dragging = true;
    return true;
}

bool xui_splitter_move(const xui_splitter *splitter, xui_point point, float *position)
{
    const float axis_position = splitter->axis == XUI_SPLIT_Y ? point.y : point.x;
    if (!splitter->dragging || !isfinite(axis_position) || !position) return false;
    *position = axis_position - splitter->drag_offset;
    return true;
}

void xui_splitter_cancel(xui_splitter *splitter)
{
    splitter->dragging = false;
    splitter->drag_offset = 0;
}

static void draw_focus(const xui_renderer *renderer, xui_rect bounds, xui_color color)
{
    if (bounds.width < 4 || bounds.height < 4) return;
    void *context = renderer->context;
    renderer->fill_rectangle(context, (xui_rect){bounds.x, bounds.y, bounds.width, 1}, color);
    renderer->fill_rectangle(context, (xui_rect){bounds.x, bounds.y + bounds.height - 1, bounds.width, 1}, color);
    renderer->fill_rectangle(context, (xui_rect){bounds.x, bounds.y, 1, bounds.height}, color);
    renderer->fill_rectangle(context, (xui_rect){bounds.x + bounds.width - 1, bounds.y, 1, bounds.height}, color);
}

static void fill_widget(const xui_renderer *renderer, xui_rect bounds, float radius, xui_color color)
{
    if (radius > 0 && renderer->fill_rounded_rectangle) {
        const float capped = fminf(radius, fminf(bounds.width, bounds.height) / 2);
        renderer->fill_rounded_rectangle(renderer->context, bounds, capped, color);
    } else {
        renderer->fill_rectangle(renderer->context, bounds, color);
    }
}

bool xui_measure_text(const xui_renderer *renderer, const char *text, float size, xui_point *extent)
{
    if (!renderer || !renderer->measure_text || !text || !extent || !valid_font_size(size)) return false;
    return renderer->measure_text(renderer->context, text, size, extent);
}

/* UI lifecycle and theme */

xui_theme xui_default_theme(void)
{
    return (xui_theme){xui_default_button_style(), xui_default_tree_style()};
}

xui_ui *xui_create(xui_color background)
{
    xui_ui *ui = calloc(1, sizeof(*ui));
    if (!ui) return NULL;
    ui->hovered = ui->pressed = no_hit;
    ui->focused = ui->captured = NONE;
    ui->theme = xui_default_theme();
    if (append_widget(ui, NONE, (widget){.kind = PANEL, .color = background}) == NONE) {
        free(ui);
        return NULL;
    }
    return ui;
}

bool xui_set_theme(xui_ui *ui, const xui_theme *theme)
{
    if (!ui) return false;
    const xui_theme resolved = theme ? *theme : xui_default_theme();
    if (!valid_font_size(resolved.button.text_size) || !valid_tree_style(resolved.tree)) return false;
    ui->theme = resolved;
    ui->hovered = ui->pressed = no_hit;
    return true;
}

xui_theme xui_get_theme(const xui_ui *ui)
{
    return ui ? ui->theme : xui_default_theme();
}

void xui_destroy(xui_ui *ui)
{
    if (!ui) return;
    for (size_t index = 0; index < ui->count; ++index) {
        free(ui->widgets[index].text);
        free(ui->widgets[index].layout_event);
        release_tree(ui->widgets[index].tree);
    }
    free(ui->widgets);
    free(ui);
}

size_t xui_widget_checkpoint(const xui_ui *ui)
{
    return ui->count;
}

void xui_rollback_widgets(xui_ui *ui, size_t checkpoint)
{
    while (ui->count > checkpoint) {
        widget *value = &ui->widgets[--ui->count];
        widget *parent = &ui->widgets[value->parent];
        parent->last_child = value->previous;
        if (value->previous == NONE) parent->first_child = NONE;
        else ui->widgets[value->previous].next = NONE;
        free(value->text);
        free(value->layout_event);
        release_tree(value->tree);
    }
}

void xui_own_layout_event(xui_ui *ui, xui_widget_id id, void *binding)
{
    ui->widgets[id].layout_event = binding;
}

/* Panel */

xui_widget_id xui_add_panel(xui_ui *ui, xui_widget_id parent, xui_rect bounds, xui_color color)
{
    if (parent == NONE) return NONE;
    return append_widget(ui, parent, (widget){.kind = PANEL, .bounds = bounds, .color = color});
}

bool xui_set_panel_focus_target(xui_ui *ui, xui_widget_id panel, xui_widget_id target)
{
    if (!ui || panel >= ui->count || ui->widgets[panel].kind != PANEL ||
        (target != XUI_INVALID_WIDGET && (target == XUI_ROOT || target >= ui->count))) return false;
    ui->widgets[panel].paint_focus_target = target == XUI_INVALID_WIDGET ? XUI_ROOT : target;
    return true;
}

static void draw_panel(const xui_ui *ui, const widget *value,
                       const xui_renderer *renderer, xui_rect bounds)
{
    if (value->paint_focus_target == XUI_ROOT || value->paint_focus_target == ui->focused) {
        fill_widget(renderer, bounds, value->corner_radius, value->color);
    }
}

/* Label */

xui_widget_id xui_add_label(xui_ui *ui, xui_widget_id parent, xui_rect bounds, const char *text,
                            float size, xui_color color)
{
    return add_text_widget(ui, parent, text,
        (widget){.kind = LABEL, .bounds = bounds, .color = color, .text_size = size});
}

bool xui_set_label_alignment(xui_ui *ui, xui_widget_id id, xui_text_alignment alignment)
{
    if (!ui || id >= ui->count || ui->widgets[id].kind != LABEL ||
        (alignment != XUI_TEXT_LEADING && alignment != XUI_TEXT_CENTER)) return false;
    ui->widgets[id].text_alignment = alignment;
    return true;
}

static void draw_label(const widget *value, const xui_renderer *renderer, void *context, xui_rect bounds)
{
    renderer->draw_text(context, bounds, value->text, value->text_size, value->color, value->text_alignment);
}

/* Button */

xui_button_style xui_default_button_style(void)
{
    return (xui_button_style){{33, 89, 162, 255}, {39, 109, 195, 255}, {25, 68, 124, 255},
        {255, 255, 255, 255}, 16.0f};
}

xui_widget_id xui_add_button(xui_ui *ui, xui_widget_id parent, xui_rect bounds, const char *text,
                             xui_click_fn click, void *context, const xui_button_style *style)
{
    const xui_button_style resolved = style ? *style : xui_default_button_style();
    return add_text_widget(ui, parent, text, (widget){.kind = BUTTON, .bounds = bounds,
        .text_size = resolved.text_size, .button_style = resolved, .use_theme = !style,
        .click = click, .context = context});
}

bool xui_set_button_callback(xui_ui *ui, xui_widget_id id, xui_click_fn click, void *context)
{
    if (!ui || id >= ui->count || ui->widgets[id].kind != BUTTON) return false;
    ui->widgets[id].click = click;
    ui->widgets[id].context = context;
    return true;
}

void xui_invoke_button_action(const xui_button_action *action)
{
    if (action && action->invoke) action->invoke(action->context);
}

bool xui_dispatch_button_shortcut(const xui_button_action *action, const xui_input_event *event, bool enabled)
{
    if (!action || !action->invoke || !event || action->key == XUI_KEY_UNKNOWN ||
        event->type != XUI_INPUT_KEY_DOWN || event->data.key.code != action->key ||
        event->modifiers != action->modifiers) return false;
    if (enabled && !event->data.key.repeat) xui_invoke_button_action(action);
    return true;
}

static void draw_button(const xui_ui *ui, xui_widget_id id, const widget *value,
                        const xui_renderer *renderer, void *context, xui_rect bounds)
{
    const xui_button_style *style = value->use_theme ? &ui->theme.button : &value->button_style;
    xui_color fill = style->normal;
    if (id == ui->hovered.widget) fill = id == ui->pressed.widget ? style->pressed : style->hover;
    fill_widget(renderer, bounds, value->corner_radius, fill);
    renderer->draw_text(context, bounds, value->text, style->text_size, style->text, XUI_TEXT_CENTER);
}

static void activate_button(const widget *value)
{
    if (value->click) value->click(value->context);
}

static unsigned button_key(const widget *value, xui_key key, bool repeat)
{
    if (key != XUI_KEY_ENTER && key != XUI_KEY_SPACE) return 0;
    if (!repeat) activate_button(value);
    return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
}

/* Tree */

static const float tree_padding = 8.0f;
static const float disclosure_width = 16.0f;
static const float bubble_padding_x = 16.0f;
static const float bubble_padding_y = 9.0f;
static const float bubble_gap = 6.0f;

xui_tree_style xui_default_tree_style(void)
{
    return (xui_tree_style){{26, 35, 49, 255}, {40, 54, 73, 255}, {43, 77, 120, 255},
        {225, 235, 248, 255}, {142, 165, 193, 255}, 24.0f, 16.0f, 15.0f};
}

static bool valid_tree_style(xui_tree_style style)
{
    return isfinite(style.row_height) && style.row_height >= 1 &&
        isfinite(style.indent) && style.indent >= 0 && valid_font_size(style.text_size);
}

static const xui_tree_style *tree_style(const xui_ui *ui, const widget *value)
{
    return value->use_theme ? &ui->theme.tree : &value->tree_style;
}

static void release_tree(tree_data *tree)
{
    if (!tree || --tree->references) return;
    for (size_t index = 0; index < tree->count; ++index) {
        free(tree->nodes[index].id);
        free(tree->nodes[index].label);
        free((void *)tree->nodes[index].style.language);
        free((void *)tree->nodes[index].style.bold);
    }
    free(tree->nodes);
    free(tree->by_id);
    free(tree->visible);
    free(tree);
}

static void update_visible(tree_data *tree)
{
    tree->layout_ready = false;
    tree->visible_count = 0;
    for (size_t index = 0; index < tree->count;) {
        const tree_node *node = &tree->nodes[index];
        tree->visible[tree->visible_count++] = index;
        index = node->expanded ? index + 1 : node->subtree_end;
    }
}

bool xui_tree_expand_all(xui_ui *ui, xui_widget_id id, bool expanded)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    tree_data *tree = ui->widgets[id].tree;
    for (size_t i = 0; i < tree->count; ++i) {
        if (tree->nodes[i].subtree_end > i + 1) tree->nodes[i].expanded = expanded;
    }
    update_visible(tree);
    tree->scroll = 0;
    return true;
}

bool xui_tree_show_folders(xui_ui *ui, xui_widget_id id, bool show)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    ui->widgets[id].show_folders = show;
    return true;
}

static int compare_nodes(const void *left, const void *right)
{
    const tree_node *a = *(tree_node *const *)left;
    const tree_node *b = *(tree_node *const *)right;
    return strcmp(a->id, b->id);
}

static const tree_node *find_node(const tree_data *tree, const char *id)
{
    if (!tree->count || !id) return NULL;
    size_t low = 0, high = tree->count;
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        const tree_node *node = tree->by_id[middle];
        const int order = strcmp(id, node->id);
        if (order == 0) return node;
        if (order < 0) high = middle;
        else low = middle + 1;
    }
    return NULL;
}

static bool copy_text_style(xui_text_style *target, const xui_text_style *style, const char *label)
{
    if (style->kind < XUI_TEXT_PARAGRAPH || style->kind > XUI_TEXT_CODE || style->heading > 6 ||
        ((style->kind == XUI_TEXT_HEADING) != (style->heading != 0))) return false;
    target->kind = style->kind;
    target->heading = style->heading;
    if (style->language && !(target->language = copy_text(style->language))) return false;
    if (style->bold_count) {
        if (!style->bold || style->bold_count > SIZE_MAX / sizeof(*style->bold)) return false;
        const size_t length = strlen(label);
        size_t previous_end = 0;
        for (size_t i = 0; i < style->bold_count; ++i) {
            const xui_text_span span = style->bold[i];
            if (span.start < previous_end || span.start >= span.end || span.end > length ||
                ((unsigned char)label[span.start] & 0xc0) == 0x80 ||
                ((unsigned char)label[span.end] & 0xc0) == 0x80) return false;
            previous_end = span.end;
        }
        const size_t bytes = style->bold_count * sizeof(*style->bold);
        xui_text_span *spans = malloc(bytes);
        if (!spans) return false;
        memcpy(spans, style->bold, bytes);
        target->bold = spans;
        target->bold_count = style->bold_count;
    }
    return true;
}

static tree_data *create_tree(const xui_tree_node *source, size_t count, const xui_text_style *styles)
{
    if (count && !source) return NULL;
    tree_data *tree = calloc(1, sizeof(*tree));
    if (!tree) return NULL;
    tree->references = 1;
    tree->selected = NONE;
    tree->keyboard = NONE;
    tree->selection.anchor.row = tree->selection.caret.row = NONE;
    if (!count) return tree;

    tree->nodes = calloc(count, sizeof(*tree->nodes));
    tree->by_id = calloc(count, sizeof(*tree->by_id));
    tree->visible = calloc(count, sizeof(*tree->visible));
    if (!tree->nodes || !tree->by_id || !tree->visible) goto failed;

    // Reuse the visible row buffer as the ancestor stack during construction.
    size_t open_count = 0;
    for (size_t index = 0; index < count; ++index) {
        const xui_tree_node *input = &source[index];
        if (input->depth > open_count || !input->id || !input->label) goto failed;
        while (open_count > input->depth) {
            tree->nodes[tree->visible[--open_count]].subtree_end = index;
        }
        tree_node *node = &tree->nodes[index];
        ++tree->count;
        node->id = copy_text(input->id);
        node->label = copy_text(input->label);
        if (!node->id || !node->label) goto failed;
        if (styles && !copy_text_style(&node->style, &styles[index], node->label)) goto failed;
        node->depth = input->depth;
        node->expanded = input->expanded;
        tree->by_id[index] = node;
        tree->visible[open_count++] = index;
    }
    while (open_count) tree->nodes[tree->visible[--open_count]].subtree_end = count;

    qsort(tree->by_id, count, sizeof(*tree->by_id), compare_nodes);
    for (size_t index = 1; index < count; ++index) {
        if (compare_nodes(&tree->by_id[index - 1], &tree->by_id[index]) == 0) goto failed;
    }
    update_visible(tree);
    return tree;

failed:
    release_tree(tree);
    return NULL;
}

xui_widget_id xui_add_tree(xui_ui *ui, xui_widget_id parent, xui_rect bounds,
                           const xui_tree_node *nodes, size_t count, xui_select_fn select, void *context,
                           const xui_tree_style *style)
{
    const xui_tree_style resolved = style ? *style : xui_default_tree_style();
    if (parent == NONE || !valid_tree_style(resolved)) return NONE;
    tree_data *tree = create_tree(nodes, count, NULL);
    if (!tree) return NONE;
    const xui_widget_id id = append_widget(ui, parent, (widget){.kind = TREE, .bounds = bounds,
        .tree_style = resolved, .use_theme = !style, .select = select, .context = context, .tree = tree});
    if (id == NONE) release_tree(tree);
    return id;
}

bool xui_set_tree_callback(xui_ui *ui, xui_widget_id id, xui_select_fn select, void *context)
{
    if (!ui || id >= ui->count || ui->widgets[id].kind != TREE) return false;
    ui->widgets[id].select = select;
    ui->widgets[id].context = context;
    return true;
}

static bool ordered_selection(const tree_data *tree, text_mark *first, text_mark *last)
{
    *first = tree->selection.anchor;
    *last = tree->selection.caret;
    if (first->row >= tree->count || last->row >= tree->count) return false;
    if (first->row > last->row || (first->row == last->row && first->offset > last->offset)) {
        const text_mark swap = *first;
        *first = *last;
        *last = swap;
    }
    return true;
}

static void preserve_selection(const tree_data *old, tree_data *replacement)
{
    text_mark first, last;
    if (!ordered_selection(old, &first, &last)) return;
    const tree_node *start = find_node(replacement, old->nodes[first.row].id);
    if (!start) return;
    const size_t index = (size_t)(start - replacement->nodes);
    const size_t span = last.row - first.row;
    if (span >= replacement->count - index) return;
    for (size_t step = 0; step <= span; ++step) {
        const tree_node *before = &old->nodes[first.row + step];
        const tree_node *after = &replacement->nodes[index + step];
        const size_t length = strlen(after->label);
        const size_t end = step == span ? last.offset : strlen(before->label);
        if (strcmp(before->id, after->id) != 0 || length < end || (step != span && length != end) ||
            memcmp(before->label, after->label, end) != 0) return;
    }
    replacement->selection = old->selection;
    replacement->selection.anchor.row = index + (old->selection.anchor.row - first.row);
    replacement->selection.caret.row = index + (old->selection.caret.row - first.row);
}

static bool same_text_style(const xui_text_style *a, const xui_text_style *b)
{
    if (a->kind != b->kind || a->heading != b->heading || a->bold_count != b->bold_count) return false;
    if (strcmp(a->language ? a->language : "", b->language ? b->language : "") != 0) return false;
    return !a->bold_count || memcmp(a->bold, b->bold, a->bold_count * sizeof(*a->bold)) == 0;
}

static void replace_tree(xui_ui *ui, xui_widget_id id, tree_data *replacement)
{
    tree_data *previous = ui->widgets[id].tree;
    preserve_selection(previous, replacement);
    if (previous->layout_ready) {
        replacement->layout_width = previous->layout_width;
        replacement->row_height = previous->row_height;
        replacement->text_size = previous->text_size;
        replacement->indent = previous->indent;
        // Streaming updates usually retain all but the final paragraphs.
        const size_t shared = previous->count < replacement->count ? previous->count : replacement->count;
        for (size_t i = 0; i < shared; ++i) {
            const tree_node *before = &previous->nodes[i];
            tree_node *after = &replacement->nodes[i];
            if (before->depth == after->depth && strcmp(before->id, after->id) == 0 &&
                strcmp(before->label, after->label) == 0 &&
                same_text_style(&before->style, &after->style)) {
                after->text_height = before->text_height;
            }
        }
    }
    ui->widgets[id].tree = replacement;
    if (ui->hovered.widget == id) ui->hovered = no_hit;
    if (ui->pressed.widget == id && !ui->pressed.scrollbar &&
        (!ui->pressed.text || replacement->selection.anchor.row == NONE)) ui->pressed = no_hit;
    release_tree(previous);
}

static bool set_tree_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                           const xui_text_style *styles, bool scroll_to_end)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    tree_data *replacement = create_tree(nodes, count, styles);
    if (!replacement) return false;
    if (ui->pressed.widget == id && (ui->pressed.scrollbar || ui->pressed.text)) {
        replacement->scroll = ui->widgets[id].tree->scroll;
    } else if (scroll_to_end) {
        replacement->scroll = FLT_MAX;
    }
    replace_tree(ui, id, replacement);
    return true;
}

static bool refresh_tree_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                               const xui_text_style *styles, const char *selection)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    const tree_data *previous = ui->widgets[id].tree;
    tree_data *replacement = create_tree(nodes, count, styles);
    if (!replacement) return false;
    for (size_t index = 0; index < previous->count; ++index) {
        const tree_node *old = &previous->nodes[index];
        if (old->subtree_end <= index + 1) continue;
        const tree_node *match = find_node(replacement, old->id);
        if (match) replacement->nodes[match - replacement->nodes].expanded = old->expanded;
    }
    const tree_node *selected = find_node(replacement, selection);
    if (selected) replacement->selected = (size_t)(selected - replacement->nodes);
    if (previous->keyboard != NONE) {
        const tree_node *keyboard = find_node(replacement, previous->nodes[previous->keyboard].id);
        if (keyboard) replacement->keyboard = (size_t)(keyboard - replacement->nodes);
    }
    replacement->scroll = previous->scroll;
    update_visible(replacement);
    replace_tree(ui, id, replacement);
    return true;
}

bool xui_set_tree_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                        bool scroll_to_end)
{
    return set_tree_nodes(ui, id, nodes, count, NULL, scroll_to_end);
}

bool xui_refresh_tree_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                            const char *selection)
{
    return refresh_tree_nodes(ui, id, nodes, count, NULL, selection);
}

bool xui_set_tree_styled_nodes(xui_ui *ui, xui_widget_id id, const xui_tree_node *nodes, size_t count,
                               const xui_text_style *styles, bool preserve_scroll, bool scroll_to_end)
{
    return preserve_scroll ? refresh_tree_nodes(ui, id, nodes, count, styles, NULL)
                           : set_tree_nodes(ui, id, nodes, count, styles, scroll_to_end);
}

void xui_tree_clear_text_selection(xui_ui *ui, xui_widget_id id)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return;
    tree_data *tree = ui->widgets[id].tree;
    tree->selection.anchor.row = tree->selection.caret.row = NONE;
    if (ui->pressed.widget == id && ui->pressed.text) ui->pressed = no_hit;
}

bool xui_tree_set_text_geometry(xui_ui *ui, xui_widget_id id, const xui_text_geometry *geometry)
{
    if (geometry && (!geometry->hit || !geometry->range)) return false;
    const xui_text_layout layout = {.geometry = geometry ? *geometry : (xui_text_geometry){0}};
    return xui_tree_set_text_layout(ui, id, &layout);
}

bool xui_tree_set_text_layout(xui_ui *ui, xui_widget_id id, const xui_text_layout *layout)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    if (layout && ((!!layout->geometry.hit != !!layout->geometry.range) ||
        (!!layout->height != !!layout->draw) ||
        (!!layout->styled.height != !!layout->styled.draw) ||
        (!!layout->styled.hit != !!layout->styled.range) ||
        (layout->styled.height && (!layout->height || (!!layout->geometry.hit != !!layout->styled.hit))) ||
        (layout->styled.hit && !layout->styled.height))) return false;
    ui->widgets[id].text_layout = layout ? *layout : (xui_text_layout){0};
    ui->widgets[id].tree->layout_ready = false;
    ui->widgets[id].tree->layout_width = 0;
    xui_tree_clear_text_selection(ui, id);
    return true;
}

bool xui_tree_set_continued_rows(xui_ui *ui, xui_widget_id id, const bool *continued, size_t count)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    tree_data *tree = ui->widgets[id].tree;
    if (count != tree->count) return false;
    for (size_t row = 0; row < count; ++row) tree->nodes[row].continued = continued && continued[row];
    return true;
}

bool xui_tree_set_bubble_style(xui_ui *ui, xui_widget_id id, const xui_tree_bubble_style *style)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    widget *value = &ui->widgets[id];
    const xui_tree_bubble_style resolved = style ? *style : (xui_tree_bubble_style){0};
    if (value->bubbles.matches != resolved.matches) value->tree->layout_width = -1;
    value->bubbles = resolved;
    return true;
}

bool xui_tree_set_code_background(xui_ui *ui, xui_widget_id id, xui_color color)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    ui->widgets[id].code_background = color;
    return true;
}

size_t xui_tree_copy_text(const xui_ui *ui, xui_widget_id id, char *buffer, size_t capacity)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return 0;
    const tree_data *tree = ui->widgets[id].tree;
    text_mark first, last;
    if (!ordered_selection(tree, &first, &last) || (first.row == last.row && first.offset == last.offset)) return 0;
    size_t required = 1;
    for (size_t row = first.row; row <= last.row; ++row) {
        const size_t start = row == first.row ? first.offset : 0;
        const size_t end = row == last.row ? last.offset : strlen(tree->nodes[row].label);
        const size_t newline = row != first.row && !tree->nodes[row].continued;
        if (newline > SIZE_MAX - required || end - start > SIZE_MAX - required - newline) return 0;
        required += end - start + newline;
    }
    if (required == 1) return 0;
    if (!buffer || capacity < required) return required;
    for (size_t row = first.row; row <= last.row; ++row) {
        const size_t start = row == first.row ? first.offset : 0;
        const size_t end = row == last.row ? last.offset : strlen(tree->nodes[row].label);
        if (row != first.row && !tree->nodes[row].continued) *buffer++ = '\n';
        memcpy(buffer, tree->nodes[row].label + start, end - start);
        buffer += end - start;
    }
    *buffer = '\0';
    return required;
}

/* Tree layout and drawing */

static float tree_row_top(const tree_data *tree, float row_height, size_t row)
{
    return tree->layout_ready && row ? tree->nodes[tree->visible[row - 1]].row_end : (float)row * row_height;
}

static size_t tree_row_at(const tree_data *tree, float row_height, float y)
{
    if (y <= 0) return 0;
    if (!tree->layout_ready) {
        const float row = y / row_height;
        return row < (float)tree->visible_count ? (size_t)row : tree->visible_count;
    }
    size_t first = 0, last = tree->visible_count;
    while (first < last) {
        const size_t middle = first + (last - first) / 2;
        if (y < tree->nodes[tree->visible[middle]].row_end) last = middle;
        else first = middle + 1;
    }
    return first;
}

static float tree_text_width(float width, const xui_tree_style *style, size_t depth)
{
    return width - XUI_SCROLLBAR_GUTTER - tree_padding - disclosure_width - (float)depth * style->indent;
}

static bool is_bubble(const widget *value, const tree_node *node)
{
    return value->text_layout.height && value->bubbles.matches && value->bubbles.matches(node->id);
}

static float bubble_text_width(float tree_width)
{
    const float available = tree_width - XUI_SCROLLBAR_GUTTER - 2 * tree_padding;
    return fmaxf(0, fminf(640, available * 0.74f) - 2 * bubble_padding_x);
}

static float block_inset(const tree_node *node)
{
    return node->style.kind == XUI_TEXT_CODE || node->style.kind == XUI_TEXT_QUOTE ? 10.0f : 0.0f;
}

static float block_header(const tree_node *node, const xui_tree_style *style)
{
    return node->style.kind == XUI_TEXT_CODE ? style->row_height : 0;
}

static float block_font_size(const tree_node *node, const xui_tree_style *style)
{
    return style->text_size + (node->style.heading ? (float)(7 - node->style.heading) : 0);
}

static void update_tree_layout(const widget *value, const xui_tree_style *style, float width)
{
    const xui_text_layout *layout = &value->text_layout;
    if (!layout->height) return;
    tree_data *tree = value->tree;
    const bool same_dimensions = tree->layout_width == width && tree->row_height == style->row_height &&
        tree->text_size == style->text_size && tree->indent == style->indent;
    if (tree->layout_ready && same_dimensions) return;

    const size_t top = tree->layout_ready ? tree_row_at(tree, tree->row_height, tree->scroll) : tree->visible_count;
    const float offset = top < tree->visible_count ? tree->scroll - tree_row_top(tree, tree->row_height, top) : 0;
    if (!same_dimensions) {
        for (size_t i = 0; i < tree->count; ++i) {
            tree->nodes[i].text_height = 0;
            tree->nodes[i].bubble_width = 0;
        }
    }
    float bottom = 0;
    for (size_t row = 0; row < tree->visible_count; ++row) {
        tree_node *node = &tree->nodes[tree->visible[row]];
        const bool bubble = is_bubble(value, node);
        float text_width = tree_text_width(width, style, node->depth) - 2 * block_inset(node);
        if (bubble) {
            if (!node->bubble_width) {
                const float cap = bubble_text_width(width);
                const float natural = layout->width ? layout->width(layout->geometry.context, node->label, style->text_size) : cap;
                node->bubble_width = fminf(cap, fmaxf(12, natural));
            }
            text_width = node->bubble_width;
        }
        if (!node->text_height && text_width > 0 && *node->label) {
            const float size = block_font_size(node, style);
            const float measured = layout->styled.height
                ? layout->styled.height(layout->geometry.context, node->label, size, text_width, &node->style)
                : layout->height(layout->geometry.context, node->label, size, text_width);
            if (isfinite(measured) && measured > 0) node->text_height = measured;
        }
        bottom += fmaxf(style->row_height, node->text_height +
            (bubble ? 2 * bubble_padding_y + bubble_gap : block_header(node, style) + block_inset(node)));
        node->row_end = bottom;
    }
    tree->layout_width = width;
    tree->row_height = style->row_height;
    tree->text_size = style->text_size;
    tree->indent = style->indent;
    tree->layout_ready = true;
    if (top < tree->visible_count) {
        const float start = tree_row_top(tree, style->row_height, top);
        const float end = tree_row_top(tree, style->row_height, top + 1);
        tree->scroll = start + fminf(offset, end - start - 1);
    }
}

static float max_scroll(const tree_data *tree, float row_height, float height)
{
    return fmaxf(0, tree_row_top(tree, row_height, tree->visible_count) - height);
}

bool xui_tree_at_end(const xui_ui *ui, xui_widget_id id)
{
    if (!ui || id >= ui->count || !ui->widgets[id].tree) return false;
    const widget *value = &ui->widgets[id];
    if (!value->tree->visible_count || value->tree->scroll == FLT_MAX) return true;
    xui_rect bounds, clip;
    if (!widget_rect(ui, id, &bounds, &clip)) return false;
    const xui_tree_style *style = tree_style(ui, value);
    update_tree_layout(value, style, bounds.width);
    const float viewport = clip.y + clip.height - bounds.y;
    const float limit = max_scroll(value->tree, style->row_height, viewport);
    return limit - value->tree->scroll <= 0.5f;
}

typedef struct { float limit, scroll, travel; xui_rect thumb; } scroll_metrics;

static scroll_metrics tree_scroll_metrics(const widget *value, const xui_tree_style *style, xui_rect bounds, xui_rect clip)
{
    const tree_data *tree = value->tree;
    update_tree_layout(value, style, bounds.width);
    const float viewport = clip.y + clip.height - bounds.y;
    const float limit = max_scroll(tree, style->row_height, viewport);
    if (limit == 0) return (scroll_metrics){0};
    const float scroll = fminf(tree->scroll, limit);
    const xui_rect gutter = {bounds.x + bounds.width - XUI_SCROLLBAR_GUTTER, clip.y, XUI_SCROLLBAR_GUTTER, clip.height};
    const xui_rect thumb = xui_vertical_scrollbar_thumb(gutter, viewport + limit, viewport, scroll);
    return (scroll_metrics){limit, scroll, clip.height - thumb.height, thumb};
}

static xui_rect tree_text_bounds(xui_rect bounds, const xui_tree_style *style, const tree_node *node,
                                  float top, float height, bool bubble)
{
    const size_t depth = node->depth;
    if (bubble) {
        const float width = node->bubble_width > 0 ? node->bubble_width : bubble_text_width(bounds.width);
        return (xui_rect){bounds.x + bounds.width - XUI_SCROLLBAR_GUTTER - tree_padding - bubble_padding_x - width,
            top + bubble_gap / 2 + bubble_padding_y, width, fmaxf(0, height - bubble_gap - 2 * bubble_padding_y)};
    }
    const float left = bounds.x + tree_padding + (float)depth * style->indent + disclosure_width;
    const float inset = block_inset(node);
    const float header = block_header(node, style);
    return (xui_rect){left + inset, top + header + inset / 2,
        tree_text_width(bounds.width, style, depth) - 2 * inset, fmaxf(0, height - header - inset)};
}

typedef struct { const xui_renderer *renderer; xui_rect clip; xui_color color; } text_highlight;

static void highlight_text(void *context, xui_rect bounds)
{
    const text_highlight *highlight = context;
    const xui_rect clipped = intersect(bounds, highlight->clip);
    if (clipped.width > 0 && clipped.height > 0) {
        highlight->renderer->fill_rectangle(highlight->renderer->context, clipped, highlight->color);
    }
}

static void draw_tree(const xui_ui *ui, xui_widget_id id, const xui_renderer *renderer,
                      xui_rect bounds, xui_rect clip)
{
    const widget *value = &ui->widgets[id];
    const xui_tree_style *style = tree_style(ui, value);
    const tree_data *tree = value->tree;
    const xui_text_geometry *geometry = &value->text_layout.geometry;
    void *context = renderer->context;
    renderer->fill_rectangle(context, bounds, style->background);
    const scroll_metrics metrics = tree_scroll_metrics(value, style, bounds, clip);
    const float origin_y = bounds.y - metrics.scroll;
    const float right = bounds.x + bounds.width - XUI_SCROLLBAR_GUTTER;
    const size_t first = tree_row_at(tree, style->row_height, clip.y - origin_y);
    const bool rounded_rows = value->corner_radius > 0 && renderer->fill_rounded_rectangle;
    const bool show_row_highlight = !value->focus_disabled || !geometry->hit;
    size_t focus_row = tree->keyboard;
    if (rounded_rows && focus_row == NONE && tree->visible_count) {
        focus_row = tree->selected != NONE ? tree->selected : tree->visible[0];
    }
    text_mark selected_start, selected_end;
    const bool has_text = geometry->range && ordered_selection(tree, &selected_start, &selected_end);

    for (size_t row = first; row < tree->visible_count; ++row) {
        const float offset = tree_row_top(tree, style->row_height, row);
        const float top = origin_y + offset;
        const float height = tree_row_top(tree, style->row_height, row + 1) - offset;
        if (top >= clip.y + clip.height) break;
        const size_t index = tree->visible[row];
        const tree_node *node = &tree->nodes[index];
        const bool bubble = is_bubble(value, node);
        const xui_rect row_bounds = rounded_rows
            ? (xui_rect){bounds.x, top + 1, bounds.width - XUI_SCROLLBAR_GUTTER, fmaxf(0, height - 2)}
            : (xui_rect){bounds.x, top, bounds.width - XUI_SCROLLBAR_GUTTER, height};
        if (bubble) {
            const float width = (node->bubble_width > 0 ? node->bubble_width : bubble_text_width(bounds.width)) +
                2 * bubble_padding_x;
            fill_widget(renderer, (xui_rect){right - tree_padding - width, top + bubble_gap / 2,
                width, fmaxf(0, height - bubble_gap)}, 15, value->bubbles.background);
        } else if (show_row_highlight && index == tree->selected) {
            fill_widget(renderer, row_bounds, value->corner_radius, style->selected);
        } else if (show_row_highlight && id == ui->hovered.widget && index == ui->hovered.node) {
            fill_widget(renderer, row_bounds, value->corner_radius, style->hover);
        }

        xui_rect text_bounds = tree_text_bounds(bounds, style, node, top, height, bubble);
        const float disclosure_x = text_bounds.x - disclosure_width;
        if (index + 1 < node->subtree_end && text_bounds.x <= right) {
            const float middle = top + style->row_height * 0.5f;
            if (value->show_folders) {
                /* Keep the folder inside its disclosure slot, with space before the label. */
                xui_paint_folder_icon(renderer, disclosure_x + 1, middle - XUI_FOLDER_ICON_HEIGHT * 0.5f);
                size_t children = 0;
                for (size_t child = index + 1; child < node->subtree_end; child = tree->nodes[child].subtree_end) ++children;
                char count[3 * sizeof(size_t) + 1];
                const int length = snprintf(count, sizeof(count), "%zu", children);
                const float count_width = (float)length * 7 + 4;
                if (length > 0 && text_bounds.width > count_width + 6) {
                    text_bounds.width -= count_width + 6;
                    renderer->draw_text(context, (xui_rect){right - count_width, top, count_width, height},
                        count, 12, style->indicator, XUI_TEXT_LEADING);
                }
            } else {
                renderer->fill_rectangle(context, (xui_rect){disclosure_x + 3, middle - 0.5f, 10, 1}, style->indicator);
                if (!node->expanded) {
                    renderer->fill_rectangle(context, (xui_rect){disclosure_x + 7.5f, middle - 5, 1, 10}, style->indicator);
                }
            }
        }
        if (text_bounds.width > 0) {
            const float size = block_font_size(node, style);
            const xui_styled_text_layout *styled = &value->text_layout.styled;
            xui_color accent = style->text;
            if (node->style.kind == XUI_TEXT_CODE) {
                accent.a = 36;
                const xui_color background = value->code_background.a ? value->code_background : accent;
                const float inset = block_inset(node);
                fill_widget(renderer, (xui_rect){text_bounds.x - inset, top,
                    text_bounds.width + 2 * inset, height}, 8, background);
                renderer->draw_text(context, (xui_rect){text_bounds.x, top, text_bounds.width,
                    block_header(node, style)}, node->style.language ? node->style.language : "",
                    fmaxf(1, style->text_size - 2), style->text, XUI_TEXT_LEADING);
            } else if (node->style.kind == XUI_TEXT_QUOTE || node->style.kind == XUI_TEXT_RULE) {
                accent.a = 100;
                const xui_rect mark = node->style.kind == XUI_TEXT_QUOTE
                    ? (xui_rect){text_bounds.x - block_inset(node), top + 2, 2, fmaxf(0, height - 4)}
                    : (xui_rect){text_bounds.x, top + height / 2, text_bounds.width, 1};
                renderer->fill_rectangle(context, mark, accent);
            }
            if (has_text && index >= selected_start.row && index <= selected_end.row) {
                const size_t start = index == selected_start.row ? selected_start.offset : 0;
                const size_t end = index == selected_end.row ? selected_end.offset : strlen(node->label);
                text_highlight highlight = {renderer, text_bounds, style->selected};
                if (end > start) {
                    if (styled->range) {
                        styled->range(geometry->context, node->label, size, text_bounds, start, end,
                            highlight_text, &highlight, &node->style);
                    } else {
                        geometry->range(geometry->context, node->label, size, text_bounds, start, end,
                            highlight_text, &highlight);
                    }
                } else if (!*node->label && index < selected_end.row) {
                    highlight_text(&highlight, (xui_rect){text_bounds.x, top, 4, style->row_height});
                }
            }
            const xui_color text = bubble ? value->bubbles.text : style->text;
            if (styled->draw) {
                styled->draw(geometry->context, node->label, size, text_bounds, text, &node->style);
            } else if (value->text_layout.draw) {
                value->text_layout.draw(geometry->context, node->label, size, text_bounds, text);
            } else {
                renderer->draw_text(context, text_bounds, node->label, size, text, XUI_TEXT_LEADING);
            }
        }
        if (id == ui->focused && index == focus_row) {
            if (rounded_rows) {
                fill_widget(renderer, (xui_rect){row_bounds.x + 2, top + height / 4, 2, height / 2},
                    1, style->indicator);
            } else {
                draw_focus(renderer, row_bounds, style->indicator);
            }
        }
    }
    if (metrics.limit > 0) {
        renderer->fill_rectangle(context, metrics.thumb, style->indicator);
    }
    if (id == ui->focused && tree->keyboard == NONE && !rounded_rows) draw_focus(renderer, clip, style->indicator);
}

/* Tree hit testing and interaction */

static hit hit_test_tree(const xui_ui *ui, xui_widget_id id, const widget *value,
                         xui_point position, xui_rect bounds, xui_rect clip)
{
    const tree_data *tree = value->tree;
    const xui_tree_style *style = tree_style(ui, value);
    const float height = clip.y + clip.height - bounds.y;
    update_tree_layout(value, style, bounds.width);
    const float limit = max_scroll(tree, style->row_height, height);
    const float scroll = fminf(tree->scroll, limit);
    const size_t row = tree_row_at(tree, style->row_height, position.y - bounds.y + scroll);
    const float right = bounds.x + bounds.width - XUI_SCROLLBAR_GUTTER;
    hit result = {.widget = id, .node = NONE, .viewport_height = height};
    result.scrollbar = limit > 0 && position.x >= right;
    result.text = value->text_layout.geometry.hit && tree->count && tree->visible_count == tree->count && position.x < right;
    if (row < tree->visible_count && position.x < right) {
        result.node = tree->visible[row];
        const tree_node *node = &tree->nodes[result.node];
        const float left = bounds.x + tree_padding + (float)node->depth * style->indent;
        result.disclosure = result.node + 1 < node->subtree_end &&
            (value->show_folders || (position.x >= left && position.x < left + disclosure_width &&
                left + disclosure_width <= right));
    }
    return result;
}

static bool text_position(xui_ui *ui, xui_widget_id id, xui_point point, bool dragging, text_mark *mark)
{
    if (!isfinite(point.x) || !isfinite(point.y)) return false;
    const widget *value = &ui->widgets[id];
    tree_data *tree = value->tree;
    xui_rect bounds, clip;
    if (!tree->count || tree->visible_count != tree->count || !widget_rect(ui, id, &bounds, &clip)) return false;
    const xui_tree_style *style = tree_style(ui, value);
    const xui_text_geometry *geometry = &value->text_layout.geometry;
    const scroll_metrics metrics = tree_scroll_metrics(value, style, bounds, clip);
    const float bottom = clip.y + clip.height;
    float scroll = metrics.scroll;
    if (dragging && point.y < clip.y) scroll = fmaxf(0, scroll - style->row_height);
    if (dragging && point.y >= bottom) scroll = fminf(metrics.limit, scroll + style->row_height);
    const float y = fminf(nextafterf(bottom, clip.y), fmaxf(clip.y, point.y));
    const size_t row = tree_row_at(tree, style->row_height, y - bounds.y + scroll);
    text_mark hit;
    if (row >= tree->count) {
        hit = (text_mark){tree->count - 1, strlen(tree->nodes[tree->count - 1].label)};
    } else {
        hit = (text_mark){row, 0};
        const tree_node *node = &tree->nodes[row];
        const float offset = tree_row_top(tree, style->row_height, row);
        const float height = tree_row_top(tree, style->row_height, row + 1) - offset;
        const xui_rect text_bounds = tree_text_bounds(bounds, style, node, bounds.y + offset - scroll,
            height, is_bubble(value, node));
        if (text_bounds.width <= 0) return false;
        const float size = block_font_size(node, style);
        const xui_point position = {point.x, y};
        const xui_styled_text_layout *styled = &value->text_layout.styled;
        const bool found = styled->hit
            ? styled->hit(geometry->context, node->label, size, text_bounds, position, &hit.offset, &node->style)
            : geometry->hit(geometry->context, node->label, size, text_bounds, position, &hit.offset);
        if (!found) return false;
        const size_t length = strlen(node->label);
        if (hit.offset > length) hit.offset = length;
        while (hit.offset && ((unsigned char)node->label[hit.offset] & 0xc0) == 0x80) --hit.offset;
    }
    *mark = hit;
    tree->scroll = scroll;
    return true;
}

static bool drag_text(xui_ui *ui, xui_point position)
{
    if (!ui->pressed.text) return false;
    tree_data *tree = ui->widgets[ui->pressed.widget].tree;
    const text_mark before = tree->selection.caret;
    const float old_scroll = tree->scroll;
    return text_position(ui, ui->pressed.widget, position, true, &tree->selection.caret) &&
        (before.row != tree->selection.caret.row || before.offset != tree->selection.caret.offset ||
            old_scroll != tree->scroll);
}

static bool drag_scrollbar(xui_ui *ui, float y)
{
    if (!ui->pressed.scrollbar || !isfinite(y)) return false;
    xui_rect bounds, clip;
    if (!widget_rect(ui, ui->pressed.widget, &bounds, &clip)) return false;
    const widget *value = &ui->widgets[ui->pressed.widget];
    const scroll_metrics metrics = tree_scroll_metrics(value, tree_style(ui, value), bounds, clip);
    if (metrics.travel <= 0) return false;
    const float fraction = (y - clip.y - fminf(ui->scroll_grab, metrics.thumb.height)) / metrics.travel;
    const float scroll = fminf(1, fmaxf(0, fraction)) * metrics.limit;
    value->tree->scroll = scroll;
    return scroll != metrics.scroll;
}

static void tree_press_row(xui_ui *ui, xui_point position)
{
    if (ui->pressed.text) {
        text_mark hit;
        if (!text_position(ui, ui->pressed.widget, position, false, &hit)) {
            ui->pressed = no_hit;
        } else {
            tree_data *tree = ui->widgets[ui->pressed.widget].tree;
            tree->selection = (text_selection){hit, hit};
            tree->keyboard = NONE;
        }
    } else if (ui->pressed.node != NONE) {
        ui->widgets[ui->pressed.widget].tree->keyboard = ui->pressed.node;
    }
}

static void tree_press_scrollbar(xui_ui *ui, xui_point position)
{
    if (ui->pressed.scrollbar) {
        xui_rect bounds, clip;
        if (widget_rect(ui, ui->pressed.widget, &bounds, &clip)) {
            const widget *value = &ui->widgets[ui->pressed.widget];
            const scroll_metrics metrics = tree_scroll_metrics(value, tree_style(ui, value), bounds, clip);
            if (position.y >= metrics.thumb.y && position.y < metrics.thumb.y + metrics.thumb.height) {
                value->tree->scroll = metrics.scroll;
                ui->scroll_grab = position.y - metrics.thumb.y;
            } else {
                const float page = position.y < metrics.thumb.y ? -clip.height : clip.height;
                value->tree->scroll = fminf(metrics.limit, fmaxf(0, metrics.scroll + page));
                ui->pressed = no_hit;
            }
        }
    }
}

static void select_row(widget *value, size_t index)
{
    tree_data *tree = value->tree;
    tree_node *node = &tree->nodes[index];
    tree->selected = tree->keyboard = index;
    if (value->select) {
        // Callbacks can replace the nodes. Keep the active strings alive through the call.
        ++tree->references;
        value->select(value->context, node->id, node->label);
        release_tree(tree);
    }
}

static void expand_node(xui_ui *ui, hit target, xui_point position, bool expanded)
{
    widget *value = &ui->widgets[target.widget];
    tree_data *tree = value->tree;
    tree_node *node = &tree->nodes[target.node];
    if (node->expanded == expanded) return;
    node->expanded = expanded;
    update_visible(tree);
    const xui_tree_style *style = tree_style(ui, value);
    update_tree_layout(value, style, value->bounds.width);
    tree->scroll = fminf(tree->scroll, max_scroll(tree, style->row_height, target.viewport_height));
    xui_pointer_move(ui, position);
}

static void activate_tree(xui_ui *ui, widget *value, hit target, xui_point position)
{
    if (target.disclosure) {
        expand_node(ui, target, position, !value->tree->nodes[target.node].expanded);
    } else {
        select_row(value, target.node);
    }
}

static bool tree_double_click(xui_ui *ui, hit target, xui_point position)
{
    if (target.widget == NONE || target.node == NONE) return false;
    const tree_data *tree = ui->widgets[target.widget].tree;
    if (target.node + 1 >= tree->nodes[target.node].subtree_end) return false;
    expand_node(ui, target, position, true);
    return true;
}

static bool tree_scroll(xui_ui *ui, hit target, xui_point position, float rows)
{
    const widget *value = &ui->widgets[target.widget];
    if (!value->tree) return false;
    const float row_height = tree_style(ui, value)->row_height;
    const float limit = max_scroll(value->tree, row_height, target.viewport_height);
    const float previous = fminf(value->tree->scroll, limit);
    value->tree->scroll = fminf(limit, fmaxf(0, previous + rows * row_height));
    return xui_pointer_move(ui, position) || value->tree->scroll != previous;
}

/* Visible nodes retain their preorder indices, so they can be searched by index. */
static size_t visible_row(const tree_data *tree, size_t node)
{
    size_t low = 0, high = tree->visible_count;
    while (low < high) {
        const size_t middle = low + (high - low) / 2;
        if (tree->visible[middle] == node) return middle;
        if (tree->visible[middle] < node) low = middle + 1;
        else high = middle;
    }
    return NONE;
}

static void reveal_row(tree_data *tree, float row_height, size_t row, xui_rect bounds, xui_rect clip)
{
    const float top = tree_row_top(tree, row_height, row);
    const float end = tree_row_top(tree, row_height, row + 1);
    const float offset = clip.y - bounds.y;
    const float bottom = offset + clip.height;
    const float limit = max_scroll(tree, row_height, bottom);
    float scroll = fminf(tree->scroll, limit);
    if (top - scroll < offset) scroll = top - offset;
    else if (end - scroll > bottom) scroll = fmaxf(top - offset, end - bottom);
    tree->scroll = fmaxf(0, fminf(limit, scroll));
}

static unsigned tree_key(xui_ui *ui, xui_widget_id id, xui_key key, bool repeat)
{
    widget *value = &ui->widgets[id];
    tree_data *tree = value->tree;
    if (!tree->visible_count) return 0;
    xui_rect bounds, clip;
    if (!widget_rect(ui, id, &bounds, &clip)) return 0;
    const xui_tree_style *style = tree_style(ui, value);
    const float row_height = style->row_height;
    update_tree_layout(value, style, bounds.width);
    size_t row = visible_row(tree, tree->keyboard);
    if (row == NONE) row = visible_row(tree, tree->selected);
    const bool has_row = row != NONE;
    if (!has_row) row = 0;
    const size_t last = tree->visible_count - 1;
    const size_t index = tree->visible[row];
    tree_node *node = &tree->nodes[index];

    switch (key) {
    case XUI_KEY_ENTER:
    case XUI_KEY_SPACE:
        if (!repeat) {
            reveal_row(tree, row_height, row, bounds, clip);
            select_row(value, index);
        }
        return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
    case XUI_KEY_UP:
        if (row > 0) --row;
        break;
    case XUI_KEY_DOWN:
        if (has_row && row < last) ++row;
        break;
    case XUI_KEY_HOME:
        row = 0;
        break;
    case XUI_KEY_END:
        row = last;
        break;
    case XUI_KEY_PAGE_UP:
    case XUI_KEY_PAGE_DOWN: {
        const float top = tree_row_top(tree, row_height, row);
        if (key == XUI_KEY_PAGE_UP) {
            const float target = fminf(top - 1, top - clip.height);
            const size_t previous = tree_row_at(tree, row_height, target);
            row = previous + (previous + 1 < row && tree_row_top(tree, row_height, previous) < target);
        } else {
            const size_t next = tree_row_at(tree, row_height, fmaxf(tree_row_top(tree, row_height, row + 1), top + clip.height));
            row = next < last ? next : last;
        }
        break;
    }
    case XUI_KEY_RIGHT:
        if (index + 1 < node->subtree_end) {
            if (node->expanded) ++row;
            else {
                node->expanded = true;
                update_visible(tree);
            }
        }
        break;
    case XUI_KEY_LEFT:
        if (node->expanded && index + 1 < node->subtree_end) {
            node->expanded = false;
            update_visible(tree);
        } else if (node->depth) {
            while (row > 0 && tree->nodes[tree->visible[row]].depth >= node->depth) --row;
        }
        break;
    default:
        return 0;
    }
    update_tree_layout(value, style, bounds.width);
    tree->keyboard = tree->visible[row];
    reveal_row(tree, row_height, row, bounds, clip);
    return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
}

/* Image */

static bool valid_source(xui_texture texture, xui_rect source)
{
    return !texture || (valid_bounds(source) && source.x >= 0 && source.y >= 0 &&
        source.width > 0 && source.height > 0);
}

xui_widget_id xui_add_image(xui_ui *ui, xui_widget_id parent, xui_rect bounds,
                            xui_texture texture, xui_rect source)
{
    if (parent == NONE || !valid_source(texture, source)) return NONE;
    return append_widget(ui, parent, (widget){.kind = IMAGE, .bounds = bounds, .texture = texture, .source = source});
}

bool xui_set_image(xui_ui *ui, xui_widget_id id, xui_texture texture, xui_rect source)
{
    if (!ui || id >= ui->count || ui->widgets[id].kind != IMAGE || !valid_source(texture, source)) return false;
    ui->widgets[id].texture = texture;
    ui->widgets[id].source = source;
    return true;
}

static void draw_image(const widget *value, const xui_renderer *renderer, void *context, xui_rect bounds)
{
    if (value->texture && renderer->draw_texture) {
        renderer->draw_texture(context, value->texture, value->source, bounds);
    }
}

/* Drawing traversal */

static void draw_widget(const xui_ui *ui, xui_widget_id id, const xui_renderer *renderer,
                        xui_rect parent, xui_rect parent_clip)
{
    const widget *value = &ui->widgets[id];
    if (value->hidden) return;
    const xui_rect bounds = translate(value->bounds, parent);
    const xui_rect clip = intersect(bounds, parent_clip);
    if (!(clip.width > 0 && clip.height > 0)) return;

    void *context = renderer->context;
    renderer->set_clip(context, clip);
    switch (value->kind) {
    case PANEL:
        draw_panel(ui, value, renderer, bounds);
        break;
    case LABEL:
        draw_label(value, renderer, context, bounds);
        break;
    case BUTTON:
        draw_button(ui, id, value, renderer, context, bounds);
        break;
    case TREE:
        draw_tree(ui, id, renderer, bounds, clip);
        break;
    case IMAGE:
        draw_image(value, renderer, context, bounds);
        break;
    }
    if (id == ui->focused && value->kind != TREE) draw_focus(renderer, bounds, ui->theme.tree.indicator);
    for (xui_widget_id child = value->first_child; child != NONE; child = ui->widgets[child].next) {
        draw_widget(ui, child, renderer, bounds, clip);
    }
}

void xui_draw(const xui_ui *ui, const xui_renderer *renderer)
{
    if (!ui || !renderer || !renderer->set_clip || !renderer->fill_rectangle || !renderer->draw_text) return;
    draw_widget(ui, XUI_ROOT, renderer, (xui_rect){0}, ui->widgets[XUI_ROOT].bounds);
}

/* Hit testing, focus, and input dispatch */

static hit hit_test(const xui_ui *ui, xui_widget_id id, xui_point position, xui_rect parent, xui_rect parent_clip)
{
    const widget *value = &ui->widgets[id];
    if (value->hidden) return no_hit;
    const xui_rect bounds = translate(value->bounds, parent);
    const xui_rect clip = intersect(bounds, parent_clip);
    if (!(position.x >= clip.x && position.x < clip.x + clip.width &&
          position.y >= clip.y && position.y < clip.y + clip.height)) return no_hit;

    for (xui_widget_id child = value->last_child; child != NONE; child = ui->widgets[child].previous) {
        const hit target = hit_test(ui, child, position, bounds, clip);
        if (target.widget != NONE) return target;
    }
    if (!value->tree) return value->kind == BUTTON || value->input ? (hit){.widget = id, .node = NONE} : no_hit;
    return hit_test_tree(ui, id, value, position, bounds, clip);
}

static bool same_hit(hit a, hit b)
{
    return a.widget == b.widget && a.node == b.node && a.disclosure == b.disclosure &&
        a.scrollbar == b.scrollbar && a.text == b.text;
}

bool xui_pointer_move(xui_ui *ui, xui_point position)
{
    if (!ui) return false;
    const bool scrolled = drag_scrollbar(ui, position.y);
    const bool selected = drag_text(ui, position);
    const hit previous = ui->hovered;
    ui->hovered = hit_test(ui, XUI_ROOT, position, (xui_rect){0}, ui->widgets[XUI_ROOT].bounds);
    return scrolled || selected || !same_hit(previous, ui->hovered);
}

bool xui_pointer_leave(xui_ui *ui)
{
    if (!ui) return false;
    const bool changed = ui->hovered.widget != NONE;
    ui->hovered = no_hit;
    return changed;
}

bool xui_pointer_down(xui_ui *ui, xui_point position)
{
    if (!ui) return false;
    xui_pointer_move(ui, position);
    ui->pressed = ui->hovered;
    if (ui->pressed.widget != NONE && ui->widgets[ui->pressed.widget].tree &&
        ui->pressed.node == NONE && !ui->pressed.scrollbar && !ui->pressed.text) {
        ui->pressed = no_hit;
    }
    xui_focus(ui, ui->hovered.widget);
    tree_press_row(ui, position);
    ui->captured = ui->pressed.widget;
    tree_press_scrollbar(ui, position);
    return ui->captured != NONE;
}

static void activate(xui_ui *ui, hit target, xui_point position)
{
    widget *value = &ui->widgets[target.widget];
    if (value->tree) activate_tree(ui, value, target, position);
    else activate_button(value);
}

bool xui_pointer_up(xui_ui *ui, xui_point position)
{
    if (!ui) return false;
    const bool changed = xui_pointer_move(ui, position);
    const hit pressed = ui->pressed;
    const bool captured = xui_cancel_pointer(ui);
    if (pressed.widget != NONE && !pressed.scrollbar && !pressed.text && same_hit(pressed, ui->hovered)) {
        activate(ui, ui->hovered, position);
    }
    return changed || captured;
}

bool xui_pointer_scroll(xui_ui *ui, xui_point position, float rows)
{
    if (!ui || !isfinite(rows)) return false;
    const hit target = hit_test(ui, XUI_ROOT, position, (xui_rect){0}, ui->widgets[XUI_ROOT].bounds);
    if (target.widget == NONE) return false;
    return tree_scroll(ui, target, position, rows);
}

bool xui_cancel_pointer(xui_ui *ui)
{
    if (!ui) return false;
    const bool changed = ui->captured != NONE;
    ui->pressed = no_hit;
    ui->captured = NONE;
    return changed;
}

static bool focusable(const xui_ui *ui, xui_widget_id id)
{
    const widget *value = &ui->widgets[id];
    if (value->focus_disabled) return false;
    if (value->kind != BUTTON && !value->tree && !value->input) return false;
    xui_rect bounds, clip;
    return widget_rect(ui, id, &bounds, &clip);
}

bool xui_set_input_handler(xui_ui *ui, xui_widget_id id, xui_input_fn handler, void *context)
{
    if (!ui || id >= ui->count) return false;
    ui->widgets[id].input = handler;
    ui->widgets[id].input_context = context;
    if (ui->focused == id && !focusable(ui, id)) ui->focused = NONE;
    return true;
}

bool xui_set_focus_enabled(xui_ui *ui, xui_widget_id id, bool enabled)
{
    if (!ui || id >= ui->count) return false;
    ui->widgets[id].focus_disabled = !enabled;
    if (!enabled && ui->focused == id) ui->focused = NONE;
    return true;
}

bool xui_focus(xui_ui *ui, xui_widget_id id)
{
    if (!ui || (id != NONE && (id >= ui->count || !focusable(ui, id)))) return false;
    ui->focused = id;
    return true;
}

xui_widget_id xui_focused_widget(const xui_ui *ui)
{
    return ui ? ui->focused : NONE;
}

static unsigned cycle_focus(xui_ui *ui, bool reverse)
{
    size_t id = ui->focused;
    if (id == NONE) id = reverse ? 0 : ui->count - 1;
    for (size_t count = 0; count < ui->count; ++count) {
        if (reverse) id = id == 0 ? ui->count - 1 : id - 1;
        else id = id + 1 == ui->count ? 0 : id + 1;
        if (focusable(ui, id)) {
            ui->focused = id;
            return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
        }
    }
    return 0;
}

static bool dispatch_handler(xui_ui *ui, xui_widget_id id, const xui_input_event *event)
{
    if (id == NONE) return false;
    const widget *value = &ui->widgets[id];
    return value->input && value->input(value->input_context, event);
}

static unsigned pointer_cancel(xui_ui *ui, const xui_input_event *event)
{
    const xui_widget_id owner = ui->captured;
    if (!xui_cancel_pointer(ui)) return 0;
    const bool handled = dispatch_handler(ui, owner, event);
    return XUI_INPUT_REDRAW | (handled ? XUI_INPUT_HANDLED : 0);
}

static unsigned pointer_button_input(xui_ui *ui, const xui_input_event *event)
{
    const xui_point position = event->data.pointer.position;
    if (event->data.pointer.button != XUI_POINTER_PRIMARY) {
        const hit target = hit_test(ui, XUI_ROOT, position, (xui_rect){0}, ui->widgets[XUI_ROOT].bounds);
        return dispatch_handler(ui, target.widget, event) ? XUI_INPUT_HANDLED | XUI_INPUT_REDRAW : 0;
    }

    if (event->type == XUI_INPUT_POINTER_UP) {
        const xui_widget_id captured = ui->captured;
        const xui_widget_id receiver = captured != NONE ? captured :
            hit_test(ui, XUI_ROOT, position, (xui_rect){0}, ui->widgets[XUI_ROOT].bounds).widget;
        const bool handled = dispatch_handler(ui, receiver, event);
        if (handled) {
            xui_cancel_pointer(ui);
            xui_pointer_move(ui, position);
            return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
        }
        const bool changed = xui_pointer_up(ui, position);
        if (captured != NONE) return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
        return changed ? XUI_INPUT_REDRAW : 0;
    }

    const bool moved = xui_pointer_move(ui, position);
    const xui_widget_id target = ui->hovered.widget;
    if (dispatch_handler(ui, target, event)) {
        ui->pressed = no_hit;
        ui->captured = target;
        xui_focus(ui, target);
        return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW | XUI_INPUT_CAPTURE;
    }
    const xui_widget_id previous = ui->focused;
    if (xui_pointer_down(ui, position)) return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW | XUI_INPUT_CAPTURE;
    return moved || previous != ui->focused ? XUI_INPUT_REDRAW : 0;
}

static unsigned keyboard_input(xui_ui *ui, const xui_input_event *event)
{
    xui_widget_id id = ui->focused;
    if (id != NONE && !focusable(ui, id)) id = NONE;
    if (dispatch_handler(ui, id, event)) return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
    if (event->type != XUI_INPUT_KEY_DOWN ||
        (event->modifiers & (XUI_MOD_CONTROL | XUI_MOD_ALT | XUI_MOD_SUPER))) return 0;

    const xui_key key = event->data.key.code;
    if (key == XUI_KEY_TAB) return cycle_focus(ui, (event->modifiers & XUI_MOD_SHIFT) != 0);
    if (id == NONE) return 0;
    widget *value = &ui->widgets[id];
    if (value->tree) return tree_key(ui, id, key, event->data.key.repeat);
    return value->kind == BUTTON ? button_key(value, key, event->data.key.repeat) : 0;
}

unsigned xui_dispatch_input(xui_ui *ui, const xui_input_event *event)
{
    if (!ui || !event) return 0;
    switch (event->type) {
    case XUI_INPUT_POINTER_MOVE: {
        const bool moved = xui_pointer_move(ui, event->data.pointer.position);
        const bool captured = ui->captured != NONE;
        const bool handled = dispatch_handler(ui, captured ? ui->captured : ui->hovered.widget, event);
        return (handled || captured ? XUI_INPUT_HANDLED : 0) | (handled || moved ? XUI_INPUT_REDRAW : 0);
    }
    case XUI_INPUT_POINTER_LEAVE:
        return xui_pointer_leave(ui) ? XUI_INPUT_REDRAW : 0;
    case XUI_INPUT_POINTER_CANCEL:
        return pointer_cancel(ui, event);
    case XUI_INPUT_POINTER_DOWN:
    case XUI_INPUT_POINTER_UP:
        return pointer_button_input(ui, event);
    case XUI_INPUT_POINTER_DOUBLE_CLICK: {
        const xui_point position = event->data.pointer.position;
        const hit target = hit_test(ui, XUI_ROOT, position, (xui_rect){0}, ui->widgets[XUI_ROOT].bounds);
        if (event->data.pointer.button == XUI_POINTER_PRIMARY && tree_double_click(ui, target, position)) {
            return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
        }
        xui_input_event down = *event;
        down.type = XUI_INPUT_POINTER_DOWN;
        return pointer_button_input(ui, &down);
    }
    case XUI_INPUT_SCROLL: {
        const xui_point position = event->data.scroll.position;
        const hit target = hit_test(ui, XUI_ROOT, position, (xui_rect){0}, ui->widgets[XUI_ROOT].bounds);
        if (dispatch_handler(ui, target.widget, event)) return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
        return event->data.scroll.y != 0 && xui_pointer_scroll(ui, position, event->data.scroll.y)
            ? XUI_INPUT_HANDLED | XUI_INPUT_REDRAW : 0;
    }
    case XUI_INPUT_FOCUS_LOST: {
        const bool focused = ui->focused != NONE;
        const bool hovered = xui_pointer_leave(ui);
        ui->focused = NONE;
        const xui_input_event cancel = {.type = XUI_INPUT_POINTER_CANCEL, .modifiers = event->modifiers};
        return pointer_cancel(ui, &cancel) | (focused || hovered ? XUI_INPUT_REDRAW : 0);
    }
    case XUI_INPUT_TEXT:
        if (!event->data.text || !*event->data.text) return 0;
        return keyboard_input(ui, event);
    case XUI_INPUT_KEY_DOWN:
    case XUI_INPUT_KEY_UP:
        return keyboard_input(ui, event);
    }
    return 0;
}
