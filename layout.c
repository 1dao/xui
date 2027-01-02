#include "layout.h"
#include "ui.inl"
#include "utils.h"
#include "json.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_WIDGETS = 4096, MAX_DEPTH = 64, MAX_ID_BYTES = 128 };
enum property {
    TYPE, ID, LEFT, TOP, RIGHT, BOTTOM, WIDTH, HEIGHT, TEXT, SIZE,
    COLOR, RADIUS, ALIGN, FOLDERS, CHILDREN, ON_CLICK, ON_SELECT, MODE, CHECKED, ITEMS,
    SELECTED, BOLD, VISIBLE, PLACEHOLDER, SCROLLBAR, SPLITTER, TITLE_BAR, THEME,
    FLOW, PADDING, GAP, GROW, SCROLL, FONT_FAMILY, ROW_HEIGHT, TEXT_OVERFLOW, BORDERLESS, FIT, INTERACTIVE, TEXT_SELECTABLE, COLOR_SPANS, PROPERTY_COUNT
};

static const char *const property_names[] = {
    "type", "id", "left", "top", "right", "bottom", "width", "height", "text", "size",
    "color", "radius", "align", "folders", "children", "on_click", "on_select",
    "mode", "checked", "items", "selected", "bold", "visible", "placeholder", "scrollbar",
    "splitter", "window_title_bar", "theme", "flow", "padding", "gap", "grow", "scroll", "font", "row_height", "overflow", "borderless", "fit", "interactive", "text_selectable", "color_spans"
};

typedef struct {
    const char *name;
    xui_widget_id widget;
    bool slot;
    xui_layout_control control;
    xui_layout_splitter splitter;
    const char *theme;
} layout_entry;

struct xui_layout {
    json_doc *document;
    layout_entry *entries;
    size_t count, capacity;
    xui_layout_title_bar title_bar;
};

typedef struct {
    const xui_layout_events *events;
    xui_layout_error *error;
} layout_load_options;

typedef struct {
    xui_layout_events router;
    xui_layout_event event;
    char name[];
} layout_event_binding;

static bool fail(xui_layout_error *error, const char *id, const char *message)
{
    if (error) {
        if (id) snprintf(error->message, sizeof(error->message), "%.80s: %.77s", id, message);
        else snprintf(error->message, sizeof(error->message), "%s", message);
    }
    return false;
}

static const char *string_value(json_val *value)
{
    const char *string = json_get_str(value);
    return string && strlen(string) == json_get_len(value) ? string : NULL;
}

static bool read_number(json_val *value, float *out)
{
    if (!value) return true;
    if (!json_is_num(value)) return false;
    const double number = json_get_num(value);
    if (!isfinite(number) || number < 0 || number > 1000000) return false;
    *out = (float)number;
    return true;
}

static bool read_color(json_val *value, xui_color *out)
{
    if (!value) return true;
    const char *color = string_value(value);
    const size_t length = json_get_len(value);
    if (!color || color[0] != '#' || (length != 7 && length != 9)) return false;
    uint32_t rgba;
    if (!xui_parse_hex(color + 1, length - 1, &rgba)) return false;
    if (length == 7) rgba = (rgba << 8) | 255u;
    *out = (xui_color){(uint8_t)(rgba >> 24), (uint8_t)(rgba >> 16),
        (uint8_t)(rgba >> 8), (uint8_t)rgba};
    return true;
}

static bool collect_properties(json_val *node, json_val **values, bool root, xui_layout_error *error)
{
    if (!json_is_obj(node)) return fail(error, NULL, "expected a widget object");
    const char *id = string_value(json_obj_get(node, "id"));
    json_obj_iter iterator = json_obj_iter_with(node);
    json_val *key;
    bool has_metadata = false;
    while ((key = json_obj_iter_next(&iterator))) {
        if (root && json_equals_str(key, "metadata")) {
            if (has_metadata || !json_is_obj(json_obj_iter_get_val(key)))
                return fail(error, id, "expected a single root metadata object");
            has_metadata = true;
            continue;
        }
        size_t index = 0;
        while (index < PROPERTY_COUNT && !json_equals_str(key, property_names[index])) ++index;
        if (index == PROPERTY_COUNT) return fail(error, id, "unknown widget property");
        if (values[index]) return fail(error, id, "duplicate widget property");
        values[index] = json_obj_iter_get_val(key);
    }
    return true;
}

static bool read_rules(json_val **values, xui_layout_rules *rules)
{
    if ((values[LEFT] && values[RIGHT] && values[WIDTH]) ||
        (values[TOP] && values[BOTTOM] && values[HEIGHT]) ||
        (values[RIGHT] && !values[LEFT] && !values[WIDTH]) ||
        (values[BOTTOM] && !values[TOP] && !values[HEIGHT])) return false;

    if (values[LEFT]) rules->edges |= XUI_LAYOUT_LEFT;
    if (values[TOP]) rules->edges |= XUI_LAYOUT_TOP;
    if (values[RIGHT]) rules->edges |= XUI_LAYOUT_RIGHT;
    if (values[BOTTOM]) rules->edges |= XUI_LAYOUT_BOTTOM;
    return read_number(values[LEFT], &rules->left) && read_number(values[TOP], &rules->top) &&
        read_number(values[RIGHT], &rules->right) && read_number(values[BOTTOM], &rules->bottom) &&
        read_number(values[WIDTH], &rules->width) && read_number(values[HEIGHT], &rules->height);
}

static bool read_flow(json_val **values, bool panel, xui_flow_axis parent_flow,
                      const xui_layout_rules *rules, xui_flow_layout *flow, float *grow)
{
    if (values[FLOW]) {
        const char *axis = string_value(values[FLOW]);
        if (!panel || !axis) return false;
        if (strcmp(axis, "row") == 0) flow->axis = XUI_FLOW_ROW;
        else if (strcmp(axis, "column") == 0) flow->axis = XUI_FLOW_COLUMN;
        else return false;
    }
    if ((values[PADDING] || values[GAP]) && !flow->axis) return false;
    if (!read_number(values[PADDING], &flow->padding) || !read_number(values[GAP], &flow->gap)) return false;

    if (!parent_flow) return !values[GROW];
    if (rules->edges || values[SPLITTER] || (values[WIDTH] && rules->width <= 0) ||
        (values[HEIGHT] && rules->height <= 0)) return false;
    const bool fixed = parent_flow == XUI_FLOW_ROW ? values[WIDTH] != NULL : values[HEIGHT] != NULL;
    if (!values[GROW]) return fixed;
    return !fixed && read_number(values[GROW], grow) && *grow > 0;
}

static bool remember_widget(xui_layout *layout, const char *name, xui_widget_id widget, bool slot)
{
    if (layout->count == layout->capacity) {
        const size_t capacity = layout->capacity ? layout->capacity * 2 : 16;
        layout_entry *entries = realloc(layout->entries, capacity * sizeof(*entries));
        if (!entries) return false;
        layout->entries = entries;
        layout->capacity = capacity;
    }
    layout->entries[layout->count++] = (layout_entry){.name = name, .widget = widget, .slot = slot};
    return true;
}

static bool read_control(xui_layout_control *control, json_val **values, xui_layout_error *error)
{
    if (control->type == XUI_LAYOUT_CONTROL_EDIT) {
        const char *mode = values[MODE] ? string_value(values[MODE]) : "single_line";
        if (mode && strcmp(mode, "multiline") == 0) control->mode = XUI_EDIT_MULTILINE;
        else if (mode && strcmp(mode, "read_only") == 0) control->mode = XUI_EDIT_READ_ONLY;
        else if (!mode || strcmp(mode, "single_line") != 0) return fail(error, control->id, "invalid edit mode");
        if (control->mode == XUI_EDIT_SINGLE_LINE && strpbrk(control->text, "\r\n"))
            return fail(error, control->id, "expected single-line text");
        if (values[PLACEHOLDER]) {
            const char *cue = string_value(values[PLACEHOLDER]);
            if (!cue || strpbrk(cue, "\r\n") || control->mode == XUI_EDIT_READ_ONLY)
                return fail(error, control->id, "invalid edit placeholder");
            control->edit_options.placeholder = cue;
        }
        if (values[COLOR_SPANS]) control->edit_options.color_spans = json_get_bool(values[COLOR_SPANS]);
        if (values[BORDERLESS]) control->edit_options.borderless = json_get_bool(values[BORDERLESS]);
        if (values[SCROLLBAR]) {
            const char *scrollbar = string_value(values[SCROLLBAR]);
            if (scrollbar && strcmp(scrollbar, "auto") == 0)
                control->edit_options.scrollbar = XUI_EDIT_SCROLLBAR_AUTO;
            else if (scrollbar && strcmp(scrollbar, "hidden") == 0)
                control->edit_options.scrollbar = XUI_EDIT_SCROLLBAR_HIDDEN;
            else if (!scrollbar || strcmp(scrollbar, "default") != 0)
                return fail(error, control->id, "invalid edit scrollbar");
            if (control->mode == XUI_EDIT_SINGLE_LINE && control->edit_options.scrollbar != XUI_EDIT_SCROLLBAR_DEFAULT)
                return fail(error, control->id, "scrollbar requires a multiline or read-only edit");
        }
    } else if (control->type == XUI_LAYOUT_CONTROL_CHECKBOX) {
        if (values[CHECKED] && !json_is_bool(values[CHECKED]))
            return fail(error, control->id, "expected a boolean checked value");
        control->value = json_get_bool(values[CHECKED]);
    } else if (control->type == XUI_LAYOUT_CONTROL_SELECT) {
        json_val *items = values[ITEMS];
        if (items && !json_is_arr(items)) return fail(error, control->id, "expected an array of select items");
        const size_t count = items ? json_arr_size(items) : 0;
        if (count > XUI_LAYOUT_MAX_SELECT_ITEMS) return fail(error, control->id, "too many select items");
        if (values[SELECTED] && (!json_is_uint(values[SELECTED]) || json_get_uint(values[SELECTED]) > count))
            return fail(error, control->id, "selected index is out of range");
        control->value = (int)json_get_uint(values[SELECTED]);
        control->items = count ? calloc(count, sizeof(*control->items)) : NULL;
        if (count && !control->items) return fail(error, control->id, "could not allocate select items");
        control->item_count = count;
        json_arr_iter iterator = json_arr_iter_with(items);
        for (size_t i = 0; i < count; ++i) {
            control->items[i] = string_value(json_arr_iter_next(&iterator));
            if (!control->items[i]) return fail(error, control->id, "expected string select items");
        }
    }
    return true;
}

static bool read_action(json_val *value, const char *widget, xui_action_event event,
                        const layout_load_options *options, xui_layout_event *action)
{
    if (!value) return true;
    const char *property = event == XUI_ACTION_CLICK ? "on_click" : "on_select";
    const char *name = string_value(value);
    xui_action_source source = XUI_ACTION_DEFAULT;
    if (json_is_obj(value)) {
        const char *kind = string_value(json_obj_get(value, "source"));
        name = NULL;
        if (json_obj_size(value) == 2 && kind) {
            name = string_value(json_obj_get(value, "name"));
            if (strcmp(kind, "c") == 0) source = XUI_ACTION_C;
            else if (strcmp(kind, "lua") == 0) source = XUI_ACTION_LUA;
            else name = NULL;
        }
    }
    char message[96];
    if (!name || !*name || strlen(name) > MAX_ID_BYTES) {
        snprintf(message, sizeof(message), "%s: expected an action name or a {source, name} binding", property);
        return fail(options->error, widget, message);
    }
    const xui_layout_events *router = options->events;
    if (!router || !router->emit || (router->accept && !router->accept(router->context, source, event, name))) {
        snprintf(message, sizeof(message), "%s: unresolved %saction '%.40s'", property,
            source == XUI_ACTION_C ? "C " : source == XUI_ACTION_LUA ? "Lua " : "", name);
        return fail(options->error, widget, message);
    }
    *action = (xui_layout_event){.type = event, .source = source, .name = name};
    return true;
}

static void emit_click(void *context)
{
    const layout_event_binding *binding = context;
    binding->router.emit(binding->router.context, &binding->event);
}

static void emit_selection(void *context, const char *id, const char *label)
{
    const layout_event_binding *binding = context;
    xui_layout_event event = binding->event;
    event.node_id = id;
    event.node_label = label;
    binding->router.emit(binding->router.context, &event);
}

static bool bind_event(xui_ui *ui, xui_widget_id widget, const char *id,
    xui_layout_event event, const xui_layout_events *router)
{
    if (!event.name) return true;
    const size_t bytes = strlen(event.name) + 1;
    const size_t id_bytes = id ? strlen(id) + 1 : 0;
    layout_event_binding *binding = malloc(sizeof(*binding) + bytes + id_bytes);
    if (!binding) return false;
    memcpy(binding->name, event.name, bytes);
    event.name = binding->name;
    if (id_bytes) event.id = memcpy(binding->name + bytes, id, id_bytes);
    event.widget = widget;
    binding->event = event;
    binding->router = *router;
    _xui_own_layout_event(ui, widget, binding);
    if (event.type == XUI_ACTION_CLICK) return xui_set_button_callback(ui, widget, emit_click, binding);
    return xui_set_tree_callback(ui, widget, emit_selection, binding);
}

static bool read_splitter(xui_layout_splitter *split, const char *id, xui_widget_id divider,
                          json_val *config, xui_layout_error *error)
{
    const char *axis = string_value(json_obj_get(config, "axis"));
    *split = (xui_layout_splitter){
        .id = id, .divider = divider,
        .first = string_value(json_obj_get(config, "first")),
        .second = string_value(json_obj_get(config, "second")),
    };
    if (!axis || (strcmp(axis, "x") != 0 && strcmp(axis, "y") != 0) ||
        !split->first || !*split->first || !split->second || !*split->second)
        return fail(error, id, "invalid splitter axis or pane ids");
    split->axis = strcmp(axis, "x") == 0 ? XUI_SPLIT_X : XUI_SPLIT_Y;
    json_val *size = json_obj_get(config, "size");
    json_val *position = json_obj_get(config, "position");
    json_val *first_min = json_obj_get(config, "first_min");
    json_val *second_min = json_obj_get(config, "second_min");
    if (json_obj_size(config) != (size_t)(5 + !!first_min + !!second_min) || !size || !position ||
        !read_number(size, &split->size) || split->size <= 0 || !read_number(position, &split->position) ||
        !read_number(first_min, &split->first_min) || !read_number(second_min, &split->second_min))
        return fail(error, id, "invalid splitter dimensions or properties");
    return true;
}

static bool read_title_bar(xui_layout_title_bar *bar, const char *id, json_val *config, xui_layout_error *error)
{
    if (bar->drag) return fail(error, id, "only one window title bar is allowed");
    *bar = (xui_layout_title_bar){
        string_value(json_obj_get(config, "drag")), string_value(json_obj_get(config, "minimize")),
        string_value(json_obj_get(config, "maximize")), string_value(json_obj_get(config, "close")),
    };
    if (json_obj_size(config) != 4 || !bar->drag || !*bar->drag ||
        !bar->minimize || !*bar->minimize || !bar->maximize || !*bar->maximize || !bar->close || !*bar->close)
        return fail(error, id, "expected drag, minimize, maximize and close ids");
    return true;
}

static bool load_widget(xui_layout *layout, xui_ui *ui, xui_widget_id parent, json_val *node,
                        xui_flow_axis parent_flow, unsigned depth, const layout_load_options *options)
{
    xui_layout_error *error = options->error;
    if (depth >= MAX_DEPTH || layout->count >= MAX_WIDGETS)
        return fail(error, NULL, "layout exceeds widget count or nesting limit");

    json_val *values[PROPERTY_COUNT] = {0};
    if (!collect_properties(node, values, depth == 0, error)) return false;
    const char *name = string_value(values[ID]);
    if (!name || !*name || strlen(name) > MAX_ID_BYTES)
        return fail(error, NULL, "widget id must have 1 to 128 UTF-8 bytes");

    const char *type = string_value(values[TYPE]);
    if (!type) return fail(error, name, "expected a widget type");
    const bool panel = strcmp(type, "panel") == 0;
    const bool slot = strcmp(type, "slot") == 0;
    const bool label = strcmp(type, "label") == 0;
    const bool button = strcmp(type, "button") == 0;
    const bool tree = strcmp(type, "tree") == 0;
    const bool image = strcmp(type, "image") == 0;
    const bool edit = strcmp(type, "edit") == 0;
    const bool checkbox = strcmp(type, "checkbox") == 0;
    const bool select = strcmp(type, "select") == 0;
    if (!panel && !slot && !label && !button && !tree && !image && !edit && !checkbox && !select)
        return fail(error, name, "unknown widget type");
    if (values[ON_CLICK] && !button) return fail(error, name, "on_click requires a button");
    if (values[ON_SELECT] && !tree) return fail(error, name, "on_select requires a tree");
    if (values[SCROLL] && (!panel || !json_equals_str(values[SCROLL], "vertical")))
        return fail(error, name, "scroll must be vertical on a panel");

    if ((values[CHILDREN] && (!panel || !json_is_arr(values[CHILDREN]))) ||
        (values[TEXT] && !label && !button && !edit && !checkbox) ||
        (values[SIZE] && !label && !button && !tree && !edit && !checkbox && !select) ||
        (values[FONT_FAMILY] && ((!edit && !checkbox && !select) || !string_value(values[FONT_FAMILY]))) ||
        (values[COLOR] && !panel && !label && !tree) || (values[ALIGN] && !label) ||
        (values[BOLD] && (!label || !json_is_bool(values[BOLD]))) ||
        (values[RADIUS] && !panel && !button && !tree) ||
        (values[TEXT_SELECTABLE] && (!tree || !json_is_bool(values[TEXT_SELECTABLE]))) ||
        (values[FOLDERS] && (!tree || !json_is_bool(values[FOLDERS]))) ||
        ((values[MODE] || values[PLACEHOLDER] || values[SCROLLBAR]) && !edit) ||
        (values[COLOR_SPANS] && (!edit || !json_is_bool(values[COLOR_SPANS]))) ||
        (values[BORDERLESS] && (!edit || !json_is_bool(values[BORDERLESS]))) ||
        (values[VISIBLE] && !json_is_bool(values[VISIBLE])) ||
        ((values[SPLITTER] || values[TITLE_BAR]) && !panel) || (values[CHECKED] && !checkbox) ||
        (values[THEME] && !panel && !label && !button && !edit) ||
        ((values[ITEMS] || values[SELECTED]) && !select))
        return fail(error, name, "invalid property for widget type");

    xui_layout_rules rules = {0};
    if (!read_rules(values, &rules)) return fail(error, name, "invalid bounds or conflicting edges");
    xui_flow_layout flow = {0};
    float grow = 0;
    if (!read_flow(values, panel, parent_flow, &rules, &flow, &grow))
        return fail(error, name, "invalid flow layout or item sizing");

    const char *content = values[TEXT] ? string_value(values[TEXT]) : "";
    const char *theme = values[THEME] ? string_value(values[THEME]) : NULL;
    if (values[THEME] && (!theme || !*theme || strlen(theme) > MAX_ID_BYTES))
        return fail(error, name, "theme key must have 1 to 128 UTF-8 bytes");
    const char *align = values[ALIGN] ? string_value(values[ALIGN]) : "leading";
    xui_color color = label ? (xui_color){255, 255, 255, 255} : (xui_color){0};
    float size = 14, radius = 0;
    if (!content || !align || (strcmp(align, "leading") && strcmp(align, "center")) ||
        !read_color(values[COLOR], &color) || !read_number(values[SIZE], &size) || size <= 0 ||
        !read_number(values[RADIUS], &radius))
        return fail(error, name, "invalid text, align, color, size or radius");

    xui_layout_event action = {0};
    if (!read_action(values[ON_CLICK], name, XUI_ACTION_CLICK, options, &action) ||
        !read_action(values[ON_SELECT], name, XUI_ACTION_SELECT, options, &action)) return false;

    const xui_rect bounds = {rules.left, rules.top, rules.width, rules.height};
    xui_widget_id widget;
    if (panel || slot || edit || checkbox || select) widget = xui_add_panel(ui, parent, bounds, color);
    else if (label) widget = xui_add_label(ui, parent, bounds, content, size, color);
    else if (button) widget = xui_add_button(ui, parent, bounds, content, NULL, NULL, NULL);
    else if (tree) widget = xui_add_tree(ui, parent, bounds, NULL, 0, NULL, NULL, NULL);
    else widget = xui_add_image(ui, parent, bounds, NULL, (xui_rect){0});

    if (widget == XUI_INVALID_WIDGET || !remember_widget(layout, name, widget, slot || edit))
        return fail(error, name, "could not create widget");
    xui_layout_control *control = &layout->entries[layout->count - 1].control;
    if (values[FIT] || values[INTERACTIVE]) {
        xui_image_fit fit = XUI_IMAGE_STRETCH;
        if (!image || (values[INTERACTIVE] && !json_is_bool(values[INTERACTIVE])))
            return fail(error, name, "expected image with boolean interactive");
        if (json_equals_str(values[FIT], "contain")) fit = XUI_IMAGE_CONTAIN;
        else if (json_equals_str(values[FIT], "cover")) fit = XUI_IMAGE_COVER;
        else if (values[FIT] && !json_equals_str(values[FIT], "stretch")) return fail(error, name, "invalid image fit");
        xui_set_image_fit(ui, widget, fit, values[INTERACTIVE] && json_get_bool(values[INTERACTIVE]));
    }
    if (values[SIZE] && !_xui_valid_font_size(size)) return fail(error, name, "invalid font size");
    if (values[SIZE] && (tree || button)) ui->widgets[widget].font_size = size;
    if (values[TEXT_SELECTABLE]) ui->widgets[widget].tree_rows_only = !json_get_bool(values[TEXT_SELECTABLE]);
    if (values[ROW_HEIGHT] && (!tree || !read_number(values[ROW_HEIGHT], &ui->widgets[widget].row_height) ||
        ui->widgets[widget].row_height < 1)) return fail(error, name, "invalid tree row height");
    if (values[TEXT_OVERFLOW]) {
        if (!tree || !json_equals_str(values[TEXT_OVERFLOW], "ellipsis")) return fail(error, name, "invalid tree overflow");
        ui->widgets[widget].ellipsis = true;
    }
    if (tree) {
        if (values[COLOR]) ui->widgets[widget].color = color;
        _xui_update_tree_style(ui, &ui->widgets[widget]);
    }
    layout->entries[layout->count - 1].theme = theme;
    if (values[SPLITTER] &&
        !read_splitter(&layout->entries[layout->count - 1].splitter, name, widget, values[SPLITTER], error))
        return false;
    if (values[TITLE_BAR] && !read_title_bar(&layout->title_bar, name, values[TITLE_BAR], error)) return false;
    if (edit || checkbox || select) {
        *control = (xui_layout_control){
            .type = edit ? XUI_LAYOUT_CONTROL_EDIT : checkbox ? XUI_LAYOUT_CONTROL_CHECKBOX : XUI_LAYOUT_CONTROL_SELECT,
            .widget = widget, .id = name, .text = content,
            .font_family = values[FONT_FAMILY] ? string_value(values[FONT_FAMILY]) : NULL,
            .font_size = values[SIZE] ? size : values[FONT_FAMILY] ? 14 : 0,
        };
        if (!read_control(control, values, error)) return false;
    }
    if (!bind_event(ui, widget, name, action, options->events))
        return fail(error, name, "could not bind widget event");
    if (values[SCROLL]) xui_panel_set_scrollable(ui, widget, true);
    if (rules.edges) _xui_apply_layout_rules(ui, widget, rules);
    if (values[VISIBLE]) xui_set_visible(ui, widget, json_get_bool(values[VISIBLE]));
    if (parent_flow) {
        ui->widgets[widget].layout = rules;
        ui->widgets[widget].flow_item = true;
        ui->widgets[widget].grow = grow;
    }
    if (values[RADIUS]) xui_set_corner_radius(ui, widget, radius);
    if (label && strcmp(align, "center") == 0) _xui_set_label_alignment(ui, widget, XUI_TEXT_CENTER);
    if (values[BOLD]) _xui_set_label_bold(ui, widget, json_get_bool(values[BOLD]));
    if (values[FOLDERS]) xui_tree_show_folders(ui, widget, json_get_bool(values[FOLDERS]));

    if (values[CHILDREN]) {
        json_arr_iter iterator = json_arr_iter_with(values[CHILDREN]);
        json_val *child;
        while ((child = json_arr_iter_next(&iterator))) {
            if (!load_widget(layout, ui, widget, child, flow.axis, depth + 1, options)) return false;
        }
    }
    if (flow.axis) _xui_apply_flow_layout(ui, widget, flow);
    return true;
}

static int compare_entries(const void *a, const void *b)
{
    return strcmp(((const layout_entry *)a)->name, ((const layout_entry *)b)->name);
}

xui_layout *xui_layout_load(xui_ui *ui, xui_widget_id parent,
                            const char *json, size_t size, xui_layout_error *error)
{
    return xui_layout_load_events(ui, parent, json, size, NULL, error);
}

xui_layout *xui_layout_load_events(xui_ui *ui, xui_widget_id parent, const char *json, size_t size,
                                   const xui_layout_events *events, xui_layout_error *error)
{
    if (error) *error = (xui_layout_error){.offset = SIZE_MAX};
    if (!ui || !json || !size || size > XUI_LAYOUT_MAX_BYTES) {
        fail(error, NULL, "expected a UI and 1 to 1048576 bytes of JSON");
        return NULL;
    }

    json_read_err parse_error;
    json_doc *document = json_read(json, size, &parse_error);
    if (!document) {
        if (error) error->offset = parse_error.pos;
        fail(error, NULL, parse_error.msg);
        return NULL;
    }

    xui_layout *layout = calloc(1, sizeof(*layout));
    if (!layout) {
        json_doc_free(document);
        fail(error, NULL, "could not allocate layout");
        return NULL;
    }
    layout->document = document;
    const size_t checkpoint = _xui_widget_checkpoint(ui);
    const layout_load_options options = {events, error};
    if (load_widget(layout, ui, parent, json_doc_get_root(document), XUI_FLOW_NONE, 0, &options)) {
        qsort(layout->entries, layout->count, sizeof(*layout->entries), compare_entries);
        for (size_t i = 1; i < layout->count; ++i) {
            if (compare_entries(&layout->entries[i - 1], &layout->entries[i]) == 0) {
                fail(error, layout->entries[i].name, "duplicate widget id");
                goto rollback;
            }
        }
        return layout;
    }

rollback:
    _xui_rollback_widgets(ui, checkpoint);
    xui_layout_free(layout);
    return NULL;
}

static const layout_entry *find_entry(const xui_layout *layout, const char *id)
{
    if (!layout || !id) return NULL;
    const layout_entry key = {.name = id};
    return bsearch(&key, layout->entries, layout->count,
        sizeof(*layout->entries), compare_entries);
}

xui_widget_id xui_layout_find(const xui_layout *layout, const char *id)
{
    const layout_entry *entry = find_entry(layout, id);
    return entry ? entry->widget : XUI_INVALID_WIDGET;
}

const char *xui_layout_widget_name(const xui_layout *layout, xui_widget_id widget)
{
    if (!layout) return NULL;
    for (size_t i = 0; i < layout->count; ++i) {
        if (layout->entries[i].widget == widget) return layout->entries[i].name;
    }
    return NULL;
}

xui_widget_id xui_layout_find_slot(const xui_layout *layout, const char *id)
{
    const layout_entry *entry = find_entry(layout, id);
    return entry && entry->slot ? entry->widget : XUI_INVALID_WIDGET;
}

const xui_layout_control *xui_layout_find_control(const xui_layout *layout, const char *id)
{
    const layout_entry *entry = find_entry(layout, id);
    return entry && entry->control.type != XUI_LAYOUT_CONTROL_NONE ? &entry->control : NULL;
}

size_t xui_layout_widget_count(const xui_layout *layout)
{
    return layout ? layout->count : 0;
}

const xui_layout_control *xui_layout_control_at(const xui_layout *layout, size_t index)
{
    if (!layout || index >= layout->count || layout->entries[index].control.type == XUI_LAYOUT_CONTROL_NONE)
        return NULL;
    return &layout->entries[index].control;
}

const xui_layout_splitter *xui_layout_splitter_at(const xui_layout *layout, size_t index)
{
    if (!layout || index >= layout->count || !layout->entries[index].splitter.id) return NULL;
    return &layout->entries[index].splitter;
}

const xui_layout_title_bar *xui_layout_get_title_bar(const xui_layout *layout)
{
    return layout && layout->title_bar.drag ? &layout->title_bar : NULL;
}

const char *xui_layout_theme_at(const xui_layout *layout, size_t index, xui_widget_id *widget)
{
    if (!layout || index >= layout->count || !layout->entries[index].theme) return NULL;
    if (widget) *widget = layout->entries[index].widget;
    return layout->entries[index].theme;
}

void xui_layout_free(xui_layout *layout)
{
    if (!layout) return;
    for (size_t i = 0; i < layout->count; ++i) free(layout->entries[i].control.items);
    json_doc_free(layout->document);
    free(layout->entries);
    free(layout);
}

json_doc *xui_layout_read_document(const xui_path_char *path)
{
    char *text;
    size_t len;
    if (xui_read_file(path, XUI_LAYOUT_MAX_BYTES, &text, &len) != XUI_FILE_OK) return NULL;
    json_doc *document = json_read(text, len, NULL);
    free(text);
    return document;
}

static json_val json_string(const char *text)
{
    return (json_val){.type = JSON_STRING, .as.string = {text, strlen(text)}};
}

bool xui_layout_overlay(json_val *out, json_val *object, json_val *key, json_val *value)
{
    if (!out || !json_is_obj(object) || !key || key->type != JSON_STRING || !value) return false;
    size_t count = object->as.object.count;
    if (count >= SIZE_MAX / sizeof(json_member)) return false;
    json_member *members = malloc((count + 1) * sizeof(*members));
    if (!members) return false;
    if (count) memcpy(members, object->as.object.members, count * sizeof(*members));
    size_t i = 0;
    while (i < count && (members[i].key->as.string.len != key->as.string.len ||
        memcmp(members[i].key->as.string.ptr, key->as.string.ptr, key->as.string.len))) ++i;
    members[i] = (json_member){key, value};
    *out = (json_val){.type = JSON_OBJECT};
    out->as.object.members = members;
    out->as.object.count = count + (i == count);
    return true;
}

bool xui_layout_write_metadata(const xui_path_char *path, json_val *root, const char *name, json_val *value)
{
    if (!path || !name || !*name || !value || !json_is_obj(root)) return false;
    json_val empty = {.type = JSON_OBJECT};
    json_val *metadata = json_obj_get(root, "metadata");
    if (metadata && !json_is_obj(metadata)) return false;
    if (!metadata) metadata = &empty;

    json_val metadata_key = json_string("metadata");
    json_val key = json_string(name);
    json_val updated = {0}, document = {0};
    bool ok = xui_layout_overlay(&updated, metadata, &key, value) &&
        xui_layout_overlay(&document, root, &metadata_key, &updated);
    size_t len;
    char *text = ok ? json_write_pretty(&document, &len) : NULL;
    ok = text && len <= XUI_LAYOUT_MAX_BYTES && xui_write_file_atomic(path, text, len);
    free(text);
    free(updated.as.object.members);
    free(document.as.object.members);
    return ok;
}

json_val *xui_layout_metadata(json_val *root, const char *name)
{
    return json_obj_get(json_obj_get(root, "metadata"), name);
}
