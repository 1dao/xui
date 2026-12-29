#include "ui.inl"
#include "utils.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>

const hit _xui_no_hit = {.widget = NONE, .node = NONE};

static bool _xui_cancel_pointer(xui_ui *ui);
static unsigned pointer_cancel(xui_ui *ui, const xui_input_event *event);

static bool valid_bounds(xui_rect rect)
{
    return isfinite(rect.x) && isfinite(rect.y) && isfinite(rect.width) && isfinite(rect.height);
}

bool _xui_valid_font_size(float size) { return isfinite(size) && size > 0; }

xui_widget_id _xui_append_widget(xui_ui *ui, xui_widget_id parent, widget value)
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
    if (parent == NONE || !_xui_valid_font_size(value.text_size)) return NONE;
    value.text = xui_copy_string(text);
    if (!value.text) return NONE;
    const xui_widget_id id = _xui_append_widget(ui, parent, value);
    if (id == NONE) free(value.text);
    return id;
}

bool xui_set_text(xui_ui *ui, xui_widget_id id, const char *text)
{
    if (!ui || id >= ui->count || !ui->widgets[id].text) return false;
    char *replacement = xui_copy_string(text);
    if (!replacement) return false;
    free(ui->widgets[id].text);
    ui->widgets[id].text = replacement;
    return true;
}

const char *xui_get_text(const xui_ui *ui, xui_widget_id id)
{
    return ui && id < ui->count ? ui->widgets[id].text : NULL;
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

static float content_width(const widget *value)
{
    return fmaxf(0, value->bounds.width - (value->scroll_panel ? XUI_SCROLLBAR_GUTTER : 0));
}

static float panel_scroll_limit(const xui_ui *ui, const widget *panel)
{
    float bottom = 0;
    for (xui_widget_id child = panel->first_child; child != NONE; child = ui->widgets[child].next) {
        const widget *item = &ui->widgets[child];
        if (!item->hidden) {
            const double edge = (double)item->bounds.y + item->bounds.height + panel->flow.padding;
            bottom = fmaxf(bottom, (float)fmin(edge, FLT_MAX));
        }
    }
    return fmaxf(0, bottom - fmaxf(0, panel->bounds.height));
}

static bool set_panel_scroll(xui_ui *ui, widget *panel, float position)
{
    const float limit = panel->scroll_panel ? panel_scroll_limit(ui, panel) : 0;
    position = fminf(limit, fmaxf(0, position));
    if (position == panel->panel_scroll) return false;
    panel->panel_scroll = position;
    ++ui->scroll_version;
    return true;
}

static void clamp_parent_scroll(xui_ui *ui, xui_widget_id id)
{
    const xui_widget_id parent = ui->widgets[id].parent;
    if (parent != NONE && ui->widgets[parent].scroll_panel) {
        widget *panel = &ui->widgets[parent];
        set_panel_scroll(ui, panel, panel->panel_scroll);
    }
}

static void place_anchored_widget(xui_ui *ui, xui_widget_id id)
{
    const widget *value = &ui->widgets[id];
    const xui_layout_rules rules = value->layout;
    const xui_insets insets = value->insets;
    const widget *parent = &ui->widgets[value->parent];
    xui_rect bounds = {rules.left + insets.left, rules.top + insets.top, rules.width, rules.height};
    if (rules.edges & XUI_LAYOUT_RIGHT) {
        const float end = content_width(parent) - rules.right - insets.right;
        if (rules.edges & XUI_LAYOUT_LEFT) bounds.width = fmaxf(0, end - bounds.x);
        else bounds.x = end - bounds.width;
    }
    if (rules.edges & XUI_LAYOUT_BOTTOM) {
        const float end = fmaxf(0, parent->bounds.height) - rules.bottom - insets.bottom;
        if (rules.edges & XUI_LAYOUT_TOP) bounds.height = fmaxf(0, end - bounds.y);
        else bounds.y = end - bounds.height;
    }
    update_bounds(ui, id, bounds);
}

static void place_flow_children(xui_ui *ui, const widget *container)
{
    const xui_flow_layout flow = container->flow;
    const bool row = flow.axis == XUI_FLOW_ROW;
    const float main_extent = row ? content_width(container) : container->bounds.height;
    const float cross_extent = row ? container->bounds.height : content_width(container);
    const float cross_space = fmaxf(0, cross_extent - 2 * flow.padding);
    float fixed = 0, total_grow = 0;
    size_t count = 0;
    for (xui_widget_id child = container->first_child; child != NONE; child = ui->widgets[child].next) {
        const widget *item = &ui->widgets[child];
        if (!item->flow_item || item->hidden) continue;
        fixed += row ? item->layout.width : item->layout.height;
        total_grow += item->grow;
        ++count;
    }
    if (!count) return;
    const float remaining = fmaxf(0, main_extent - 2 * flow.padding - fixed - (count - 1) * flow.gap);
    float offset = flow.padding;
    for (xui_widget_id child = container->first_child; child != NONE; child = ui->widgets[child].next) {
        const widget *item = &ui->widgets[child];
        if (!item->flow_item || item->hidden) continue;
        const float main = item->grow > 0 ? remaining * (item->grow / total_grow) :
            (row ? item->layout.width : item->layout.height);
        const float preferred_cross = row ? item->layout.height : item->layout.width;
        const float cross = preferred_cross > 0 ? fminf(preferred_cross, cross_space) : cross_space;
        const float cross_offset = flow.padding + (cross_space - cross) / 2;
        update_bounds(ui, child, row ? (xui_rect){offset, cross_offset, main, cross}
                                     : (xui_rect){cross_offset, offset, cross, main});
        offset += main + flow.gap;
    }
}

void _xui_apply_flow_layout(xui_ui *ui, xui_widget_id id, xui_flow_layout flow)
{
    widget *value = &ui->widgets[id];
    value->flow = flow;
    place_flow_children(ui, value);
}

static void layout_children(xui_ui *ui, widget *value)
{
    if (value->flow.axis != XUI_FLOW_NONE) place_flow_children(ui, value);
    for (xui_widget_id child = value->first_child; child != NONE; child = ui->widgets[child].next) {
        if (ui->widgets[child].layout.edges) place_anchored_widget(ui, child);
    }
    if (value->scroll_panel) set_panel_scroll(ui, value, value->panel_scroll);
}

static void update_bounds(xui_ui *ui, xui_widget_id id, xui_rect bounds)
{
    widget *value = &ui->widgets[id];
    const bool resized = value->bounds.width != bounds.width || value->bounds.height != bounds.height;
    value->bounds = bounds;
    if (resized) layout_children(ui, value);
}

bool xui_panel_set_scrollable(xui_ui *ui, xui_widget_id id, bool enabled)
{
    if (!ui || id == XUI_ROOT || id >= ui->count || ui->widgets[id].kind != PANEL) return false;
    widget *panel = &ui->widgets[id];
    if (panel->scroll_panel == enabled) return true;
    if (ui->pressed.widget == id && ui->pressed.scrollbar) _xui_cancel_pointer(ui);
    panel->scroll_panel = enabled;
    if (!enabled) set_panel_scroll(ui, panel, 0);
    layout_children(ui, panel);
    return true;
}

bool xui_panel_get_scroll(const xui_ui *ui, xui_widget_id id, float *position, float *limit)
{
    if (!ui || id >= ui->count || !ui->widgets[id].scroll_panel || !position || !limit) return false;
    const widget *panel = &ui->widgets[id];
    *limit = panel_scroll_limit(ui, panel);
    *position = panel->panel_scroll;
    return true;
}

bool xui_panel_set_scroll(xui_ui *ui, xui_widget_id id, float position)
{
    if (!ui || id >= ui->count || !ui->widgets[id].scroll_panel || !isfinite(position)) return false;
    set_panel_scroll(ui, &ui->widgets[id], position);
    return true;
}

void _xui_apply_layout_rules(xui_ui *ui, xui_widget_id id, xui_layout_rules rules)
{
    ui->widgets[id].layout = rules;
    ui->widgets[id].insets = (xui_insets){0};
    place_anchored_widget(ui, id);
    clamp_parent_scroll(ui, id);
}

bool xui_set_layout_insets(xui_ui *ui, xui_widget_id id, xui_insets insets)
{
    if (!ui || id == XUI_ROOT || id >= ui->count) return false;
    widget *value = &ui->widgets[id];
    if (!value->layout.edges) return false;
    const float offsets[] = {insets.left, insets.top, insets.right, insets.bottom};
    const unsigned anchors[] = {XUI_LAYOUT_LEFT, XUI_LAYOUT_TOP, XUI_LAYOUT_RIGHT, XUI_LAYOUT_BOTTOM};
    for (size_t i = 0; i < sizeof(offsets) / sizeof(*offsets); ++i) {
        if (!isfinite(offsets[i]) || offsets[i] < 0 || offsets[i] > 1000000 ||
            (offsets[i] != 0 && !(value->layout.edges & anchors[i]))) return false;
    }
    value->insets = insets;
    place_anchored_widget(ui, id);
    clamp_parent_scroll(ui, id);
    return true;
}

bool xui_set_bounds(xui_ui *ui, xui_widget_id id, xui_rect bounds)
{
    if (!ui || id >= ui->count || ui->widgets[id].flow_item || !valid_bounds(bounds)) return false;
    ui->widgets[id].layout.edges = 0;
    ui->widgets[id].insets = (xui_insets){0};
    update_bounds(ui, id, bounds);
    clamp_parent_scroll(ui, id);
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
    if (ui->widgets[id].flow_item) place_flow_children(ui, &ui->widgets[ui->widgets[id].parent]);
    clamp_parent_scroll(ui, id);
    if (!visible) {
        if (within_widget(ui, ui->focused, id)) ui->focused = NONE;
        if (within_widget(ui, ui->hovered.widget, id)) ui->hovered = _xui_no_hit;
        if (within_widget(ui, ui->captured, id) || within_widget(ui, ui->pressed.widget, id))
            _xui_cancel_pointer(ui);
    }
    return true;
}

bool xui_is_enabled(const xui_ui *ui, xui_widget_id id)
{
    if (!ui || id >= ui->count) return false;
    for (; id != NONE; id = ui->widgets[id].parent) {
        if (ui->widgets[id].disabled) return false;
    }
    return true;
}

bool xui_set_enabled(xui_ui *ui, xui_widget_id id, bool enabled)
{
    if (!ui || id >= ui->count) return false;
    if (ui->widgets[id].disabled == !enabled) return true;
    ui->widgets[id].disabled = !enabled;
    if (!enabled) {
        if (within_widget(ui, ui->focused, id)) ui->focused = NONE;
        if (within_widget(ui, ui->hovered.widget, id)) ui->hovered = _xui_no_hit;
        if (within_widget(ui, ui->captured, id)) {
            const xui_input_event cancel = {.type = XUI_INPUT_POINTER_CANCEL};
            pointer_cancel(ui, &cancel);
        }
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

xui_rect _xui_intersect(xui_rect a, xui_rect b)
{
    const float left = fmaxf(a.x, b.x), top = fmaxf(a.y, b.y);
    const float right = fminf(a.x + a.width, b.x + b.width);
    const float bottom = fminf(a.y + a.height, b.y + b.height);
    return (xui_rect){left, top, right - left, bottom - top};
}

static xui_rect child_clip(const widget *parent, xui_rect bounds, xui_rect clip)
{
    if (!parent->scroll_panel) return clip;
    bounds.width = content_width(parent);
    return _xui_intersect(bounds, clip);
}

static xui_rect child_origin(const widget *parent, xui_rect bounds)
{
    bounds.y -= parent->panel_scroll;
    return bounds;
}

bool _xui_widget_rect(const xui_ui *ui, xui_widget_id id, xui_rect *bounds, xui_rect *clip)
{
    const widget *value = &ui->widgets[id];
    if (value->hidden) return false;
    if (id == XUI_ROOT) {
        *bounds = *clip = value->bounds;
    } else {
        if (!_xui_widget_rect(ui, value->parent, bounds, clip)) return false;
        const widget *parent = &ui->widgets[value->parent];
        *clip = child_clip(parent, *bounds, *clip);
        if (value->action_tree) {
            if (!_xui_tree_action_bounds(ui, value, bounds)) return false;
        } else *bounds = translate(value->bounds, child_origin(parent, *bounds));
        *clip = _xui_intersect(*bounds, *clip);
    }
    return clip->width > 0 && clip->height > 0;
}

bool xui_get_bounds(const xui_ui *ui, xui_widget_id id, xui_rect *bounds)
{
    if (!ui || id >= ui->count || !bounds) return false;
    if (ui->widgets[id].action_tree) return _xui_tree_action_bounds(ui, &ui->widgets[id], bounds);
    *bounds = ui->widgets[id].bounds;
    for (id = ui->widgets[id].parent; id != NONE; id = ui->widgets[id].parent) {
        const widget *parent = &ui->widgets[id];
        *bounds = translate(*bounds, child_origin(parent, parent->bounds));
    }
    return true;
}

bool xui_get_visible_bounds(const xui_ui *ui, xui_widget_id id, xui_rect *bounds)
{
    if (!bounds) return false;
    *bounds = (xui_rect){0};
    xui_rect window, clip;
    if (!ui || id >= ui->count || !_xui_widget_rect(ui, id, &window, &clip)) return false;
    *bounds = clip;
    return true;
}

xui_rect _xui_vertical_scrollbar_thumb(xui_rect gutter, float content, float viewport, float offset)
{
    const float limit = content - viewport;
    if (!(limit > 0 && viewport > 0 && gutter.height > 0)) return (xui_rect){0};
    const float height = fmaxf(fminf(gutter.height, 14), gutter.height * (viewport / content));
    const float fraction = fminf(1, fmaxf(0, offset / limit));
    return (xui_rect){gutter.x + gutter.width - 7, gutter.y + (gutter.height - height) * fraction, 3, height};
}

static xui_rect panel_scroll_thumb(const widget *panel, xui_rect bounds, float limit)
{
    const float width = fminf(bounds.width, XUI_SCROLLBAR_GUTTER);
    const xui_rect gutter = {bounds.x + bounds.width - width, bounds.y, width, bounds.height};
    xui_rect thumb = _xui_vertical_scrollbar_thumb(gutter, bounds.height + limit, bounds.height, panel->panel_scroll);
    thumb.x = fmaxf(gutter.x, thumb.x);
    thumb.width = fminf(gutter.width, thumb.width);
    return thumb;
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

static float rounded_inset(float radius, float y)
{
    if (y >= radius) return 0;
    const float fraction = y / radius;
    return radius * (1 - sqrtf(fraction * (2 - fraction)));
}

static void stroke_widget(const xui_renderer *renderer, xui_rect bounds, float radius, float width, xui_color color)
{
    const float half = fminf(bounds.width, bounds.height) / 2;
    if (half <= 0 || width <= 0 || !color.a) return;
    radius = fminf(radius, half);
    width = fminf(width, half);
    if (renderer->stroke_rounded_rectangle) {
        renderer->stroke_rounded_rectangle(renderer->context, bounds, radius, width, color);
        return;
    }

    /* A renderer with only rectangular fills can leave the center open using
     * horizontal bands. Cap the number of bands for large radii. */
    const float cap = fmaxf(radius, width);
    const float inner_radius = fmaxf(0, radius - width);
    const float step = fmaxf(1, cap / 32);
    for (float top = 0; top < cap; ) {
        const float end = fminf(top + step, top < width ? width : cap);
        const float height = end - top;
        const float y = top + height / 2;
        const float outer = rounded_inset(radius, y);
        const float bottom = bounds.y + bounds.height - end;
        if (top < width) {
            const float span = bounds.width - 2 * outer;
            renderer->fill_rectangle(renderer->context, (xui_rect){bounds.x + outer, bounds.y + top, span, height}, color);
            renderer->fill_rectangle(renderer->context, (xui_rect){bounds.x + outer, bottom, span, height}, color);
        } else {
            const float inner = width + rounded_inset(inner_radius, y - width);
            const float span = fmaxf(0, inner - outer);
            const float right = bounds.x + bounds.width - inner;
            renderer->fill_rectangle(renderer->context, (xui_rect){bounds.x + outer, bounds.y + top, span, height}, color);
            renderer->fill_rectangle(renderer->context, (xui_rect){right, bounds.y + top, span, height}, color);
            renderer->fill_rectangle(renderer->context, (xui_rect){bounds.x + outer, bottom, span, height}, color);
            renderer->fill_rectangle(renderer->context, (xui_rect){right, bottom, span, height}, color);
        }
        top = end;
    }
    const float side = bounds.height - 2 * cap;
    if (side > 0) {
        renderer->fill_rectangle(renderer->context, (xui_rect){bounds.x, bounds.y + cap, width, side}, color);
        renderer->fill_rectangle(renderer->context,
            (xui_rect){bounds.x + bounds.width - width, bounds.y + cap, width, side}, color);
    }
}

void _xui_draw_focus(const xui_renderer *renderer, xui_rect bounds, xui_color color)
{
    _xui_draw_rounded_focus(renderer, bounds, 0, color);
}

void _xui_draw_rounded_focus(const xui_renderer *renderer, xui_rect bounds, float radius, xui_color color)
{
    if (bounds.width >= 4 && bounds.height >= 4) stroke_widget(renderer, bounds, radius, 1, color);
}

void _xui_fill_widget(const xui_renderer *renderer, xui_rect bounds, float radius, xui_color color)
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
    if (!renderer || !renderer->measure_text || !text || !extent || !_xui_valid_font_size(size)) return false;
    return renderer->measure_text(renderer->context, text, size, extent);
}

/* UI lifecycle and theme */

static xui_theme _xui_default_theme(void)
{
    return (xui_theme){.button = xui_default_button_style(), .tree = xui_default_tree_style()};
}

xui_color _xui_control_outline(const xui_theme *theme)
{
    return theme->control.outline.a ? theme->control.outline : theme->tree.indicator;
}

/* A transparent tree shows the canvas beneath it. Native RGB controls need
 * the actual surface color instead of the transparent color's RGB bytes. */
xui_color _xui_native_background(const xui_ui *ui, xui_color override)
{
    if (override.a) return override;
    if (ui->theme.tree.background.a) return ui->theme.tree.background;
    const xui_color root = ui->widgets[XUI_ROOT].color;
    return root.a ? root : xui_default_tree_style().background;
}

xui_ui *xui_create(xui_color background)
{
    xui_ui *ui = calloc(1, sizeof(*ui));
    if (!ui) return NULL;
    ui->hovered = ui->pressed = _xui_no_hit;
    ui->focused = ui->captured = NONE;
    ui->theme = _xui_default_theme();
    if (_xui_append_widget(ui, NONE, (widget){.kind = PANEL, .color = background}) == NONE) {
        free(ui);
        return NULL;
    }
    return ui;
}

bool xui_set_theme(xui_ui *ui, const xui_theme *theme)
{
    if (!ui) return false;
    const xui_theme resolved = theme ? *theme : _xui_default_theme();
    if (!_xui_valid_font_size(resolved.button.text_size) || !_xui_valid_tree_style(resolved.tree)) return false;
    ui->theme = resolved;
    for (size_t i = 0; i < ui->count; ++i)
        if (ui->widgets[i].tree) _xui_update_tree_style(ui, &ui->widgets[i]);
    ui->hovered = ui->pressed = _xui_no_hit;
    return true;
}

xui_theme xui_get_theme(const xui_ui *ui)
{
    return ui ? ui->theme : _xui_default_theme();
}

void xui_destroy(xui_ui *ui)
{
    if (!ui) return;
    for (size_t index = 0; index < ui->count; ++index) {
        free(ui->widgets[index].text);
        free(ui->widgets[index].action_node);
        free(ui->widgets[index].layout_event);
        _xui_release_tree(ui->widgets[index].tree);
    }
    free(ui->widgets);
    free(ui);
}

size_t _xui_widget_checkpoint(const xui_ui *ui)
{
    return ui->count;
}

void _xui_rollback_widgets(xui_ui *ui, size_t checkpoint)
{
    while (ui->count > checkpoint) {
        widget *value = &ui->widgets[--ui->count];
        widget *parent = &ui->widgets[value->parent];
        parent->last_child = value->previous;
        if (value->previous == NONE) parent->first_child = NONE;
        else ui->widgets[value->previous].next = NONE;
        free(value->text);
        free(value->action_node);
        free(value->layout_event);
        _xui_release_tree(value->tree);
    }
}

void _xui_own_layout_event(xui_ui *ui, xui_widget_id id, void *binding)
{
    ui->widgets[id].layout_event = binding;
}

/* Panel */

xui_widget_id xui_add_panel(xui_ui *ui, xui_widget_id parent, xui_rect bounds, xui_color color)
{
    if (parent == NONE) return NONE;
    return _xui_append_widget(ui, parent, (widget){.kind = PANEL, .bounds = bounds, .color = color});
}

bool xui_set_panel_focus_target(xui_ui *ui, xui_widget_id panel, xui_widget_id target)
{
    if (!ui || panel >= ui->count || ui->widgets[panel].kind != PANEL ||
        (target != XUI_INVALID_WIDGET && (target == XUI_ROOT || target >= ui->count))) return false;
    ui->widgets[panel].paint_focus_target = target == XUI_INVALID_WIDGET ? XUI_ROOT : target;
    return true;
}

bool xui_panel_set_frame(xui_ui *ui, xui_widget_id id, float width, xui_color color)
{
    if (!ui || id >= ui->count || !isfinite(width) || width < 0 || ui->widgets[id].kind != PANEL) return false;
    ui->widgets[id].frame_width = width;
    ui->widgets[id].frame_color = color;
    return true;
}

static void draw_panel(const xui_ui *ui, const widget *value,
                       const xui_renderer *renderer, xui_rect bounds)
{
    if (value->paint_focus_target != XUI_ROOT && value->paint_focus_target != ui->focused) return;
    const float half = fminf(bounds.width, bounds.height) / 2;
    const float radius = fminf(value->corner_radius, half);
    const float width = fminf(value->frame_width, half);
    if (width <= 0) {
        _xui_fill_widget(renderer, bounds, radius, value->color);
        return;
    }
    stroke_widget(renderer, bounds, radius, width, value->frame_color);

    const xui_rect inner = {bounds.x + width, bounds.y + width, bounds.width - 2 * width,
        bounds.height - 2 * width};
    if (value->color.a && inner.width > 0 && inner.height > 0)
        _xui_fill_widget(renderer, inner, fmaxf(0, radius - width), value->color);
}

/* Label */

xui_widget_id xui_add_label(xui_ui *ui, xui_widget_id parent, xui_rect bounds, const char *text,
                            float size, xui_color color)
{
    return add_text_widget(ui, parent, text,
        (widget){.kind = LABEL, .bounds = bounds, .color = color, .text_size = size});
}

bool _xui_set_label_alignment(xui_ui *ui, xui_widget_id id, xui_text_alignment alignment)
{
    if (!ui || id >= ui->count || ui->widgets[id].kind != LABEL ||
        (alignment != XUI_TEXT_LEADING && alignment != XUI_TEXT_CENTER)) return false;
    ui->widgets[id].text_alignment = alignment;
    return true;
}

void _xui_set_label_bold(xui_ui *ui, xui_widget_id id, bool bold)
{
    ui->widgets[id].bold = bold;
}

static void draw_label(const widget *value, const xui_renderer *renderer, void *context, xui_rect bounds)
{
    if (value->bold && renderer->draw_bold_text) {
        renderer->draw_bold_text(context, bounds, value->text, value->text_size, value->color, value->text_alignment);
    } else {
        renderer->draw_text(context, bounds, value->text, value->text_size, value->color, value->text_alignment);
    }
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
    xui_color text = style->text;
    if (!xui_is_enabled(ui, id)) {
        text.r = (text.r + fill.r) / 2;
        text.g = (text.g + fill.g) / 2;
        text.b = (text.b + fill.b) / 2;
    }
    _xui_fill_widget(renderer, bounds, value->corner_radius, fill);
    if (id == ui->focused)
        _xui_draw_rounded_focus(renderer, bounds, value->corner_radius, _xui_control_outline(&ui->theme));
    renderer->draw_text(context, bounds, value->text, value->font_size ? value->font_size : style->text_size, text, XUI_TEXT_CENTER);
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
    return _xui_append_widget(ui, parent, (widget){.kind = IMAGE, .bounds = bounds, .texture = texture, .source = source});
}

bool xui_set_image(xui_ui *ui, xui_widget_id id, xui_texture texture, xui_rect source)
{
    if (!ui || id >= ui->count || ui->widgets[id].kind != IMAGE || !valid_source(texture, source)) return false;
    ui->widgets[id].zoom = 1;
    ui->widgets[id].pan = (xui_point){0};
    ui->widgets[id].texture = texture;
    ui->widgets[id].source = source;
    return true;
}

bool xui_set_image_fit(xui_ui *ui, xui_widget_id id, xui_image_fit fit, bool interactive)
{
    if (!ui || id >= ui->count || ui->widgets[id].kind != IMAGE || (unsigned)fit > XUI_IMAGE_COVER) return false;
    widget *image = &ui->widgets[id];
    image->fit = fit;
    image->interactive = interactive;
    image->zoom = 1;
    image->pan = (xui_point){0};
    return true;
}

static float pan_limit(float offset, float extra)
{
    float limit = fmaxf(0, extra * 0.5f);
    return fminf(limit, fmaxf(-limit, offset));
}

static xui_rect image_rect(const widget *image, xui_rect box)
{
    float w = box.width, h = box.height;
    if (image->fit != XUI_IMAGE_STRETCH && image->source.width > 0 && image->source.height > 0) {
        float sx = w / image->source.width, sy = h / image->source.height;
        float scale = image->fit == XUI_IMAGE_CONTAIN ? fminf(sx, sy) : fmaxf(sx, sy);
        w = image->source.width * scale;
        h = image->source.height * scale;
    }
    w *= fmaxf(1, image->zoom);
    h *= fmaxf(1, image->zoom);
    return (xui_rect){box.x + (box.width - w) / 2 + pan_limit(image->pan.x, w - box.width),
        box.y + (box.height - h) / 2 + pan_limit(image->pan.y, h - box.height), w, h};
}

bool xui_image_bounds(const xui_ui *ui, xui_widget_id id, xui_rect *out)
{
    if (!out || !xui_get_bounds(ui, id, out) || ui->widgets[id].kind != IMAGE) return false;
    *out = image_rect(&ui->widgets[id], *out);
    return true;
}

static bool image_input(xui_ui *ui, xui_widget_id id, const xui_input_event *event)
{
    widget *image = &ui->widgets[id];
    xui_rect box, clip;
    if (!image->interactive || !image->texture || !_xui_widget_rect(ui, id, &box, &clip)) return false;
    if (event->type == XUI_INPUT_POINTER_DOWN && event->data.pointer.button == XUI_POINTER_PRIMARY) {
        image->drag = event->data.pointer.position;
        return true;
    }
    xui_rect rect = image_rect(image, box);
    float x = box.x + box.width / 2, y = box.y + box.height / 2;
    float dx = rect.x + rect.width / 2 - x, dy = rect.y + rect.height / 2 - y;
    if (event->type == XUI_INPUT_SCROLL && event->data.scroll.y != 0) {
        xui_point p = event->data.scroll.position;
        float zoom = fminf(16, fmaxf(1, image->zoom * powf(1.15f, -event->data.scroll.y)));
        float ratio = zoom / image->zoom;
        dx = dx * ratio + (p.x - x) * (1 - ratio);
        dy = dy * ratio + (p.y - y) * (1 - ratio);
        image->zoom = zoom;
    } else if (event->type == XUI_INPUT_POINTER_MOVE && ui->captured == id) {
        xui_point p = event->data.pointer.position;
        dx += p.x - image->drag.x;
        dy += p.y - image->drag.y;
        image->drag = p;
    } else return false;
    rect = image_rect(image, box);
    image->pan = (xui_point){pan_limit(dx, rect.width - box.width), pan_limit(dy, rect.height - box.height)};
    return true;
}

static void draw_image(const widget *value, const xui_renderer *renderer, void *context, xui_rect bounds)
{
    if (value->texture && renderer->draw_texture) {
        renderer->draw_texture(context, value->texture, value->source, image_rect(value, bounds));
    }
}

/* Drawing traversal */

static void draw_widget(const xui_ui *ui, xui_widget_id id, const xui_renderer *renderer,
                        xui_rect parent, xui_rect parent_clip)
{
    const widget *value = &ui->widgets[id];
    if (value->hidden) return;
    xui_rect bounds = translate(value->bounds, parent);
    if (value->action_tree && !_xui_tree_action_bounds(ui, value, &bounds)) return;
    const xui_rect clip = _xui_intersect(bounds, parent_clip);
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
        _xui_draw_tree(ui, id, renderer, bounds, clip);
        break;
    case IMAGE:
        draw_image(value, renderer, context, bounds);
        break;
    }
    if (id == ui->focused && value->kind != TREE && value->kind != BUTTON)
        _xui_draw_focus(renderer, bounds, _xui_control_outline(&ui->theme));
    const xui_rect origin = child_origin(value, bounds);
    const xui_rect children = child_clip(value, bounds, clip);
    for (xui_widget_id child = value->first_child; child != NONE; child = ui->widgets[child].next) {
        draw_widget(ui, child, renderer, origin, children);
    }
    if (value->scroll_panel) {
        const xui_rect thumb = panel_scroll_thumb(value, bounds, panel_scroll_limit(ui, value));
        const float width = content_width(value);
        const xui_rect gutter = _xui_intersect(clip, (xui_rect){bounds.x + width,
            bounds.y, bounds.width - width, bounds.height});
        if (thumb.height > 0 && gutter.width > 0 && gutter.height > 0) {
            renderer->set_clip(context, gutter);
            _xui_fill_widget(renderer, thumb, 1.5f, _xui_control_outline(&ui->theme));
        }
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
    if (value->hidden || value->disabled) return _xui_no_hit;
    xui_rect bounds = translate(value->bounds, parent);
    if (value->action_tree && !_xui_tree_action_bounds(ui, value, &bounds)) return _xui_no_hit;
    const xui_rect clip = _xui_intersect(bounds, parent_clip);
    if (!(position.x >= clip.x && position.x < clip.x + clip.width &&
          position.y >= clip.y && position.y < clip.y + clip.height)) return _xui_no_hit;

    const xui_rect origin = child_origin(value, bounds);
    const xui_rect children = child_clip(value, bounds, clip);
    for (xui_widget_id child = value->last_child; child != NONE; child = ui->widgets[child].previous) {
        const hit target = hit_test(ui, child, position, origin, children);
        if (target.widget != NONE) return target;
    }
    if (value->scroll_panel) return (hit){.widget = id, .node = NONE,
        .scrollbar = position.x >= bounds.x + content_width(value) && panel_scroll_limit(ui, value) > 0};
    if (!value->tree) return value->kind == BUTTON || value->input || value->interactive ? (hit){.widget = id, .node = NONE} : _xui_no_hit;
    return _xui_hit_test_tree(ui, id, value, position, bounds, clip);
}

static bool same_hit(hit a, hit b)
{
    return a.widget == b.widget && a.node == b.node && a.disclosure == b.disclosure &&
        a.scrollbar == b.scrollbar && a.text == b.text;
}

xui_widget_id _xui_widget_at(const xui_ui *ui, xui_point position)
{
    return hit_test(ui, XUI_ROOT, position, (xui_rect){0}, ui->widgets[XUI_ROOT].bounds).widget;
}

static bool drag_panel_scrollbar(xui_ui *ui, float y)
{
    widget *panel = &ui->widgets[ui->pressed.widget];
    xui_rect bounds, clip;
    if (!isfinite(y) || !_xui_widget_rect(ui, ui->pressed.widget, &bounds, &clip)) return false;
    const float limit = panel_scroll_limit(ui, panel);
    const xui_rect thumb = panel_scroll_thumb(panel, bounds, limit);
    const float travel = bounds.height - thumb.height;
    if (travel <= 0 || limit <= 0) return false;
    const float fraction = (y - bounds.y - fminf(ui->scroll_grab, thumb.height)) / travel;
    return set_panel_scroll(ui, panel, fminf(1, fmaxf(0, fraction)) * limit);
}

bool _xui_pointer_move(xui_ui *ui, xui_point position)
{
    if (!ui) return false;
    const bool panel_bar = ui->pressed.scrollbar && ui->widgets[ui->pressed.widget].scroll_panel;
    const bool scrolled = panel_bar ? drag_panel_scrollbar(ui, position.y) : _xui_drag_scrollbar(ui, position.y);
    const bool selected = _xui_drag_text(ui, position);
    const hit previous = ui->hovered;
    ui->hovered = hit_test(ui, XUI_ROOT, position, (xui_rect){0}, ui->widgets[XUI_ROOT].bounds);
    return scrolled || selected || !same_hit(previous, ui->hovered) ||
        previous.action_group != ui->hovered.action_group;
}

static bool _xui_pointer_leave(xui_ui *ui)
{
    if (!ui) return false;
    const bool changed = ui->hovered.widget != NONE;
    ui->hovered = _xui_no_hit;
    return changed;
}

static bool press_panel_scrollbar(xui_ui *ui, widget *panel, float y)
{
    xui_rect bounds, clip;
    if (!_xui_widget_rect(ui, ui->pressed.widget, &bounds, &clip)) return false;
    const xui_rect thumb = panel_scroll_thumb(panel, bounds, panel_scroll_limit(ui, panel));
    ui->captured = ui->pressed.widget;
    if (y >= thumb.y && y < thumb.y + thumb.height) {
        ui->scroll_grab = y - thumb.y;
    } else {
        const float page = y < thumb.y ? -bounds.height : bounds.height;
        set_panel_scroll(ui, panel, panel->panel_scroll + page);
        ui->pressed = _xui_no_hit;
    }
    return true;
}

static bool _xui_pointer_down(xui_ui *ui, xui_point position)
{
    if (!ui) return false;
    _xui_pointer_move(ui, position);
    ui->pressed = ui->hovered;
    if (ui->pressed.widget != NONE) {
        widget *value = &ui->widgets[ui->pressed.widget];
        if (value->scroll_panel) {
            if (ui->pressed.scrollbar) return press_panel_scrollbar(ui, value, position.y);
            ui->pressed = _xui_no_hit;
        } else if (value->tree && ui->pressed.node == NONE && !ui->pressed.scrollbar && !ui->pressed.text) {
            ui->pressed = _xui_no_hit;
        }
    }
    xui_focus(ui, ui->hovered.widget);
    _xui_tree_press_row(ui, position);
    ui->captured = ui->pressed.widget;
    _xui_tree_press_scrollbar(ui, position);
    return ui->captured != NONE;
}

static void activate(xui_ui *ui, hit target, xui_point position)
{
    widget *value = &ui->widgets[target.widget];
    if (value->tree) _xui_activate_tree(ui, value, target, position);
    else activate_button(value);
}

static bool _xui_pointer_up(xui_ui *ui, xui_point position)
{
    if (!ui) return false;
    const bool changed = _xui_pointer_move(ui, position);
    const hit pressed = ui->pressed;
    const bool captured = _xui_cancel_pointer(ui);
    if (pressed.widget != NONE && !pressed.scrollbar && !pressed.text && same_hit(pressed, ui->hovered)) {
        activate(ui, ui->hovered, position);
    }
    return changed || captured;
}

static bool _xui_pointer_scroll(xui_ui *ui, hit target, float rows)
{
    if (!isfinite(rows) || rows == 0 || target.widget == NONE) return false;
    xui_widget_id tree = ui->widgets[target.widget].action_tree;
    if (tree) {
        xui_rect bounds, clip;
        if (!_xui_widget_rect(ui, tree, &bounds, &clip)) return false;
        target.widget = tree;
        target.viewport_height = clip.y + clip.height - bounds.y;
    }
    if (_xui_tree_scroll(ui, target, rows)) return true;
    for (xui_widget_id id = target.widget; id != NONE; id = ui->widgets[id].parent) {
        widget *value = &ui->widgets[id];
        if (value->scroll_panel && set_panel_scroll(ui, value, value->panel_scroll + rows * 24))
            return true;
    }
    return false;
}

static bool _xui_cancel_pointer(xui_ui *ui)
{
    if (!ui) return false;
    const bool changed = ui->captured != NONE;
    ui->pressed = _xui_no_hit;
    ui->captured = NONE;
    return changed;
}

static bool focusable(const xui_ui *ui, xui_widget_id id)
{
    const widget *value = &ui->widgets[id];
    if (value->focus_disabled || !xui_is_enabled(ui, id)) return false;
    if (value->kind != BUTTON && !value->tree && !value->input) return false;
    xui_rect bounds, clip;
    return _xui_widget_rect(ui, id, &bounds, &clip);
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
    if (value->input) return value->input(value->input_context, event);
    return value->kind == IMAGE && image_input(ui, id, event);
}

static unsigned pointer_cancel(xui_ui *ui, const xui_input_event *event)
{
    const xui_widget_id owner = ui->captured;
    if (!_xui_cancel_pointer(ui)) return 0;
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
            _xui_cancel_pointer(ui);
            _xui_pointer_move(ui, position);
            return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
        }
        const bool changed = _xui_pointer_up(ui, position);
        if (captured != NONE) return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
        return changed ? XUI_INPUT_REDRAW : 0;
    }

    const bool moved = _xui_pointer_move(ui, position);
    const xui_widget_id target = ui->hovered.widget;
    if (dispatch_handler(ui, target, event)) {
        ui->pressed = _xui_no_hit;
        if (!xui_is_enabled(ui, target)) return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW;
        ui->captured = target;
        xui_focus(ui, target);
        return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW | XUI_INPUT_CAPTURE;
    }
    const xui_widget_id previous = ui->focused;
    if (_xui_pointer_down(ui, position)) return XUI_INPUT_HANDLED | XUI_INPUT_REDRAW | XUI_INPUT_CAPTURE;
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
    if (value->tree) return _xui_tree_key(ui, id, key, event->data.key.repeat);
    return value->kind == BUTTON ? button_key(value, key, event->data.key.repeat) : 0;
}

static unsigned dispatch_input(xui_ui *ui, const xui_input_event *event)
{
    switch (event->type) {
    case XUI_INPUT_POINTER_MOVE: {
        const bool moved = _xui_pointer_move(ui, event->data.pointer.position);
        const bool captured = ui->captured != NONE;
        const bool handled = dispatch_handler(ui, captured ? ui->captured : ui->hovered.widget, event);
        return (handled || captured ? XUI_INPUT_HANDLED : 0) | (handled || moved ? XUI_INPUT_REDRAW : 0);
    }
    case XUI_INPUT_POINTER_LEAVE:
        return _xui_pointer_leave(ui) ? XUI_INPUT_REDRAW : 0;
    case XUI_INPUT_POINTER_CANCEL:
        return pointer_cancel(ui, event);
    case XUI_INPUT_POINTER_DOWN:
    case XUI_INPUT_POINTER_UP:
        return pointer_button_input(ui, event);
    case XUI_INPUT_POINTER_DOUBLE_CLICK: {
        const xui_point position = event->data.pointer.position;
        const hit target = hit_test(ui, XUI_ROOT, position, (xui_rect){0}, ui->widgets[XUI_ROOT].bounds);
        if (event->data.pointer.button == XUI_POINTER_PRIMARY && _xui_tree_double_click(ui, target, position)) {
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
        const bool scrolled = _xui_pointer_scroll(ui, target, event->data.scroll.y);
        const bool moved = event->data.scroll.y != 0 && _xui_pointer_move(ui, position);
        return scrolled ? XUI_INPUT_HANDLED | XUI_INPUT_REDRAW : moved ? XUI_INPUT_REDRAW : 0;
    }
    case XUI_INPUT_FOCUS_LOST: {
        const bool focused = ui->focused != NONE;
        const bool hovered = _xui_pointer_leave(ui);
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

unsigned xui_dispatch_input(xui_ui *ui, const xui_input_event *event)
{
    if (!ui || !event) return 0;
    const size_t before = ui->scroll_version;
    const unsigned flags = dispatch_input(ui, event);
    return before == ui->scroll_version ? flags : flags | XUI_INPUT_LAYOUT | XUI_INPUT_REDRAW;
}
