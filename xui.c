#include "xui.h"
#include "xui_host.h"
#include "ui.inl"
#ifdef _WIN32
#include "win32.h"
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct window_shortcut {
    struct window_shortcut *next;
    xui_key key;
    unsigned modifiers;
    xui_widget_id edit;
    char action[];
} window_shortcut;

typedef struct queued_event {
    struct queued_event *next;
    xui_window_event_kind kind;
    xui_layout_event data;
    xui_rect viewport;
    char strings[];
} queued_event;

typedef struct window_splitter window_splitter;

struct xui_window {
    xui_ui *ui;
    xui_layout *layout;
    xui_window_host *host;
    bool splitter_changed;
    queued_event *first, *last, *current;
    window_shortcut *shortcuts;
    window_splitter *splitters;
    size_t count;
    xui_widget_id file_drop_target;
    bool file_drag_over;
    xui_rect viewport;
    bool queue_failed;
    bool setting_control;
    bool close_reported;
    bool form_active, custom_form_style;
    xui_form_style form_style;
};

struct window_splitter {
    window_splitter *next;
    xui_window *window;
    xui_splitter state;
    xui_widget_id parent, first, second, divider;
    float requested;
    bool collapsed;
};

static void enqueue_control(void *context, xui_widget_id slot, bool submit);
static bool enqueue_shortcut(void *context, const xui_input_event *key, xui_widget_id edit);
static void layout_splitters(void *context);
static void enqueue_context_menu(void *context, xui_point point);

static bool window_error(char *error, size_t capacity, const char *message)
{
    if (error && capacity) snprintf(error, capacity, "%s", message);
    return false;
}

void xui_window_destroy(xui_window *window)
{
    if (!window) return;
    _xui_window_host_destroy(window->host);
    xui_layout_free(window->layout);
    xui_destroy(window->ui);
    while (window->first) {
        queued_event *event = window->first;
        window->first = event->next;
        free(event);
    }
    while (window->shortcuts) {
        window_shortcut *shortcut = window->shortcuts;
        window->shortcuts = shortcut->next;
        free(shortcut);
    }
    while (window->splitters) {
        window_splitter *splitter = window->splitters;
        window->splitters = splitter->next;
        free(splitter);
    }
    free(window->current);
    free(window);
}

xui_window *xui_window_open(int width, int height, const char *title)
{
    if (width < 1 || width > 16384 || height < 1 || height > 16384) return NULL;
    if (!title) title = "xui";
    xui_window *window = calloc(1, sizeof(*window));
    if (!window) return NULL;
    window->file_drop_target = XUI_INVALID_WIDGET;
    window->ui = xui_create((xui_color){20, 27, 39, 255});
    window->host = window->ui
        ? _xui_window_host_create(window->ui, (int)width, (int)height, title,
            enqueue_control, enqueue_shortcut, layout_splitters, enqueue_context_menu, window) : NULL;
    if (!window->host) {
        xui_window_destroy(window);
        return NULL;
    }
    xui_get_bounds(window->ui, XUI_ROOT, &window->viewport);
    return window;
}

bool xui_window_set_form_style(xui_window *window, const xui_form_style *style)
{
    if (xui_window_closed(window)) return false;
    window->custom_form_style = style != NULL;
    if (style) window->form_style = *style;
    return true;
}

static bool valid_form(const xui_form *form)
{
    if (!form || !form->title || !*form->title || !form->accept || !*form->accept || !form->cancel ||
        !*form->cancel || (form->alternate && !*form->alternate) ||
        (form->confirm_alternate && !form->alternate) || (form->reset && form->alternate) ||
        (form->apply && !*form->apply) || (form->reset && !*form->reset) ||
        form->field_count > XUI_FORM_MAX_FIELDS ||
        (form->field_count && (!form->fields || !form->submit))) return false;
    for (size_t i = 0; i < form->field_count; ++i) {
        const xui_form_field *field = &form->fields[i];
        if (!field->label || !*field->label || (field->options != NULL) != (field->option_count != 0) ||
            field->option_count > XUI_LAYOUT_MAX_SELECT_ITEMS ||
            (field->password && field->option_count) ||
            (field->color_swatch && (field->password || field->option_count)) ||
            (field->reset_value && (field->option_count || strpbrk(field->reset_value, "\r\n"))) ||
            (field->value && strpbrk(field->value, "\r\n"))) return false;
        for (size_t j = 0; j < field->option_count; ++j) {
            if (!field->options[j].label || !field->options[j].value) return false;
        }
    }
    return true;
}

static const char *update_palette(const xui_palette_editor *editor, const char *const *values, bool save)
{
    uint32_t rgb[XUI_FORM_MAX_FIELDS];
    for (size_t i = 0; i < editor->count; ++i) {
        const char *value = values[i];
        rgb[i] = editor->fields[i].default_rgb;
        if (*value && (strlen(value) != 7 || *value != '#' || !xui_parse_hex(value + 1, 6, &rgb[i])))
            return editor->invalid_color ? editor->invalid_color : "Expected #RRGGBB or an empty field";
    }
    return editor->update(editor->context, rgb, editor->count, save);
}

static const char *preview_palette(void *context, const char *const *values, size_t count)
{
    (void)count;
    return update_palette(context, values, false);
}

static const char *submit_palette(void *context, const char *const *values, size_t count)
{
    (void)count;
    return update_palette(context, values, true);
}

xui_form_result xui_window_edit_palette(xui_window *window, const xui_palette_editor *editor,
    char *error, size_t capacity)
{
    if (!editor || !editor->update || !editor->fields || !editor->count ||
        editor->count > XUI_FORM_MAX_FIELDS) return XUI_FORM_ERROR;
    xui_form_field fields[XUI_FORM_MAX_FIELDS];
    uint32_t original[XUI_FORM_MAX_FIELDS];
    char initial[XUI_FORM_MAX_FIELDS][8], reset[XUI_FORM_MAX_FIELDS][8];
    for (size_t i = 0; i < editor->count; ++i) {
        const xui_palette_field *field = &editor->fields[i];
        if (field->rgb > 0xffffff || field->default_rgb > 0xffffff) return XUI_FORM_ERROR;
        original[i] = field->rgb;
        snprintf(initial[i], sizeof(initial[i]), "#%06X", (unsigned)field->rgb);
        snprintf(reset[i], sizeof(reset[i]), "#%06X", (unsigned)field->default_rgb);
        fields[i] = (xui_form_field){.label = field->label, .value = initial[i],
            .color_swatch = true, .reset_value = reset[i]};
    }
    const xui_form form = {.title = editor->title, .fields = fields, .field_count = editor->count,
        .accept = editor->accept, .cancel = editor->cancel, .apply = editor->apply, .reset = editor->reset,
        .context = (void *)editor, .preview = preview_palette, .submit = submit_palette, .preview_on_enter = true};
    xui_form_result result = xui_window_show_form(window, &form, error, capacity);
    if (result != XUI_FORM_ACCEPTED && editor->update(editor->context, original, editor->count, false))
        return XUI_FORM_ERROR;
    return result;
}

xui_form_result xui_window_show_form(xui_window *window, const xui_form *form, char *error, size_t capacity)
{
    if (xui_window_closed(window) || window->form_active || !valid_form(form)) {
        window_error(error, capacity, "Invalid form, closed window, or form already open");
        return XUI_FORM_ERROR;
    }
    const xui_theme theme = xui_get_theme(window->ui);
    const xui_color background = window->ui->widgets[XUI_ROOT].color;
    const xui_form_style style = window->custom_form_style ? window->form_style :
        (xui_form_style){background, theme.button.text, theme.button.text, _xui_control_outline(&theme),
            theme.button.normal, theme.button.pressed, theme.tree.indicator, background};
    window->form_active = true;
    const xui_form_result result = _xui_window_host_show_form(window->host, form, &style, error, capacity);
    window->form_active = false;
    return result;
}

static bool accept_event(void *context, xui_action_source source, xui_action_event type, const char *name)
{
    (void)context; (void)type; (void)name;
    return source != XUI_ACTION_C;
}

static void queue_event(xui_window *window, xui_window_event_kind kind, const xui_layout_event *data,
    xui_rect viewport)
{
    const xui_layout_event empty = {0};
    if (!data) data = &empty;
    const size_t name_size = data->name ? strlen(data->name) + 1 : 0;
    const size_t id_size = data->node_id ? strlen(data->node_id) + 1 : 0;
    const size_t label_size = data->node_label ? strlen(data->node_label) + 1 : 0;
    const size_t widget_id_size = data->id ? strlen(data->id) + 1 : 0;
    const size_t text_size = data->text ? strlen(data->text) + 1 : 0;
    queued_event *event = window->count < 4096
        ? malloc(sizeof(*event) + name_size + id_size + label_size + widget_id_size + text_size) : NULL;
    if (!event) { window->queue_failed = true; return; }
    event->next = NULL;
    event->kind = kind;
    event->data = *data;
    event->viewport = viewport;
    if (name_size) event->data.name = memcpy(event->strings, data->name, name_size);
    if (id_size) event->data.node_id = memcpy(event->strings + name_size, data->node_id, id_size);
    if (label_size) event->data.node_label = memcpy(event->strings + name_size + id_size, data->node_label, label_size);
    if (widget_id_size) event->data.id = memcpy(event->strings + name_size + id_size + label_size,
        data->id, widget_id_size);
    if (text_size) event->data.text = memcpy(event->strings + name_size + id_size + label_size + widget_id_size,
        data->text, text_size);
    if (window->last) window->last->next = event;
    else window->first = event;
    window->last = event;
    ++window->count;
}

static void enqueue_event(void *context, const xui_layout_event *data)
{
    xui_window *window = context;
    xui_layout_event event = *data;
    if (event.type == XUI_ACTION_CLICK && event.widget < window->ui->count) {
        const widget *button = &window->ui->widgets[event.widget];
        if (button->action_tree && !_xui_tree_action_target(window->ui, button, &event.node_id, &event.node_label))
            return;
    }
    queue_event(window, XUI_WINDOW_WIDGET, &event, (xui_rect){0});
}

static bool update_file_drag(void *context, xui_point point, bool active)
{
    xui_window *window = context;
    const xui_widget_id id = window->file_drop_target;
    xui_rect bounds;
    const bool over = active && xui_is_enabled(window->ui, id) &&
        xui_get_visible_bounds(window->ui, id, &bounds) &&
        point.x >= bounds.x && point.x < bounds.x + bounds.width &&
        point.y >= bounds.y && point.y < bounds.y + bounds.height;
    if (over != window->file_drag_over) {
        window->file_drag_over = over;
        queue_event(window, over ? XUI_WINDOW_FILE_DRAG_ENTER : XUI_WINDOW_FILE_DRAG_LEAVE, NULL,
            (xui_rect){.x = point.x, .y = point.y});
    }
    return over;
}

static void enqueue_file_drop(void *context, xui_point point, const char *path)
{
    const xui_layout_event data = {.text = path};
    queue_event(context, XUI_WINDOW_FILE_DROP, &data, (xui_rect){.x = point.x, .y = point.y});
}

bool xui_window_set_file_drop_target(xui_window *window, xui_widget_id id)
{
    if (xui_window_closed(window) || (id != XUI_INVALID_WIDGET && id >= window->ui->count)) return false;
    if (id == window->file_drop_target) return true;
    const bool enable = id != XUI_INVALID_WIDGET;
    if (!_xui_window_host_set_file_drop(window->host, enable ? update_file_drag : NULL,
        enable ? enqueue_file_drop : NULL)) return false;
    update_file_drag(window, (xui_point){0}, false);
    window->file_drop_target = id;
    return true;
}

static bool can_copy_tree(const xui_window *window, xui_widget_id id)
{
    return id < window->ui->count && window->ui->widgets[id].tree_copy_enabled &&
        xui_tree_copy_text(window->ui, id, NULL, 0) != 0;
}

static bool copy_tree(xui_window *window, xui_widget_id id)
{
    char *text;
    if (!xui_window_read_tree_selection(window, id, &text)) return false;
    const bool copied = text && xui_window_set_clipboard(window, text);
    xui_window_free_text(text);
    return copied;
}

static void enqueue_context_menu(void *context, xui_point point)
{
    xui_window *window = context;
    const hit target = _xui_hit_at(window->ui, point);
    const xui_widget_id id = target.widget;
    if (can_copy_tree(window, id)) {
        const xui_popup_item item = {.label = "Copy", .enabled = true};
        size_t selected;
        const xui_window_result result = xui_window_popup_menu(window, point, &item, 1, &selected);
        if (result == XUI_WINDOW_OK) copy_tree(window, id);
        if (result != XUI_WINDOW_ERROR) return;
    }
    const xui_layout_event data = {.widget = id, .id = xui_layout_widget_name(window->layout, id),
        .node_id = _xui_tree_hit_id(window->ui, target)};
    queue_event(window, XUI_WINDOW_CONTEXT_MENU, &data, (xui_rect){.x = point.x, .y = point.y});
}

static bool enqueue_shortcut(void *context, const xui_input_event *key, xui_widget_id edit)
{
    xui_window *window = context;
    const window_shortcut *match = NULL;
    for (const window_shortcut *item = window->shortcuts; item && *item->action; item = item->next) {
        if (item->key != key->data.key.code || item->modifiers != key->modifiers) continue;
        if (item->edit == XUI_INVALID_WIDGET) match = item;
        else if (item->edit == edit) {
            match = item;
            break;
        }
    }
    if (!match) {
        if (key->data.key.code != XUI_KEY_C || key->modifiers != xui_window_primary_modifier() ||
            !_xui_window_host_canvas_focused(window->host)) return false;
        const xui_widget_id id = xui_focused_widget(window->ui);
        return can_copy_tree(window, id) && (key->data.key.repeat || copy_tree(window, id));
    }
    if (!key->data.key.repeat) {
        const xui_layout_event data = {.name = match->action,
            .id = edit != XUI_INVALID_WIDGET ? xui_layout_widget_name(window->layout, edit) : NULL};
        queue_event(window, XUI_WINDOW_SHORTCUT, &data, (xui_rect){0});
    }
    return true;
}

static bool is_choice(const xui_layout_control *control)
{
    return control && (control->type == XUI_LAYOUT_CONTROL_CHECKBOX || control->type == XUI_LAYOUT_CONTROL_SELECT);
}

static void enqueue_control(void *context, xui_widget_id slot, bool submit)
{
    xui_window *window = context;
    if (window->setting_control || !xui_is_enabled(window->ui, slot)) return;
    const char *id = xui_layout_widget_name(window->layout, slot);
    if (!id) return;
    xui_layout_event event = {
        .type = submit ? XUI_ACTION_SUBMIT : XUI_ACTION_CHANGE, .source = XUI_ACTION_DEFAULT,
        .widget = slot, .id = id,
    };
    const xui_layout_control *control = xui_layout_find_control(window->layout, id);
    if (is_choice(control)) {
        event.value_type = control->type;
        if (_xui_window_host_get_choice(window->host, control, &event.value)) enqueue_event(window, &event);
        else window->queue_failed = true;
        return;
    }
    char *text = _xui_window_host_get_edit_text(window->host, slot);
    if (!text) {
        window->queue_failed = true;
        return;
    }
    event.text = text;
    enqueue_event(window, &event);
    free(text);
}

bool xui_window_load_layout_file(xui_window *window, const xui_path_char *path, char *message, size_t capacity)
{
    if (xui_window_closed(window)) return window_error(message, capacity, "The xui window is closed");
    if (window->layout) return window_error(message, capacity, "This window already has a layout");
    char *json;
    size_t length;
    switch (xui_read_file(path, XUI_LAYOUT_MAX_BYTES, &json, &length)) {
    case XUI_FILE_OK: break;
    case XUI_FILE_TOO_LARGE: return window_error(message, capacity, "Layout file exceeds 1 MiB");
    case XUI_FILE_NO_MEMORY: return window_error(message, capacity, "Could not allocate layout file buffer");
    default: return window_error(message, capacity, "Could not read layout file");
    }
    const bool loaded = xui_window_load_layout(window, json ? json : "", length, message, capacity);
    free(json);
    return loaded;
}

static bool attach_layout_splitters(xui_window *window, char *error, size_t capacity)
{
    const size_t count = xui_layout_widget_count(window->layout);
    for (size_t i = 0; i < count; ++i) {
        const xui_layout_splitter *split = xui_layout_splitter_at(window->layout, i);
        if (!split) continue;
        const xui_window_splitter options = {split->axis, split->size, split->first_min, split->second_min};
        if (xui_window_attach_splitter(window, split->divider, xui_window_find(window, split->first),
            xui_window_find(window, split->second), &options, split->position)) continue;
        snprintf(error, capacity, "Could not attach splitter '%.128s'", split->id);
        return false;
    }
    return true;
}

static void rollback_layout_splitters(xui_window *window, size_t checkpoint)
{
    window_splitter **entry = &window->splitters;
    while (*entry) {
        window_splitter *item = *entry;
        if (item->divider < checkpoint) {
            entry = &item->next;
            continue;
        }
        *entry = item->next;
        _xui_window_host_remove_splitter(window->host, item->divider);
        free(item);
    }
}

bool xui_window_load_layout(xui_window *window, const char *json, size_t length, char *message, size_t capacity)
{
    if (xui_window_closed(window) || !json) return window_error(message, capacity, "The xui window is closed or the layout is missing");
    if (window->layout) return window_error(message, capacity, "This window already has a layout");
    const xui_layout_events events = {accept_event, enqueue_event, window};
    xui_layout_error error = {0};
    const size_t checkpoint = _xui_widget_checkpoint(window->ui);
    window->layout = xui_layout_load_events(window->ui, XUI_ROOT, json, length, &events, &error);
    if (!window->layout) return window_error(message, capacity, error.message[0] ? error.message : "Could not load the xui layout");
    const size_t count = xui_layout_widget_count(window->layout);
    size_t attached = 0;
    char detail[168];
    window->setting_control = true;
    for (; attached < count; ++attached) {
        const xui_layout_control *control = xui_layout_control_at(window->layout, attached);
        if (!control) continue;
        const bool ready = control->type == XUI_LAYOUT_CONTROL_EDIT
            ? xui_window_attach_edit_with_options(window, control->widget, control->text, control->mode,
                &control->edit_options)
            : _xui_window_host_attach_choice(window->host, control);
        if (ready && control->font_size && !xui_window_set_font(window, control->widget, control->font_family, control->font_size)) {
            _xui_window_host_remove_control(window->host, control->widget);
            snprintf(detail, sizeof(detail), "Could not set font for '%.128s'", control->id);
            goto rollback;
        }
        if (!ready) {
            snprintf(detail, sizeof(detail), "Could not attach native control '%.128s'", control->id);
            goto rollback;
        }
    }
    if (!attach_layout_splitters(window, detail, sizeof(detail))) goto rollback;
#if defined(_WIN32) || defined(__APPLE__)
    const xui_layout_title_bar *bar = xui_layout_get_title_bar(window->layout);
    if (bar) {
        const xui_window_title_bar title_bar = {
            xui_window_find(window, bar->drag), xui_window_find(window, bar->minimize),
            xui_window_find(window, bar->maximize), xui_window_find(window, bar->close),
        };
        if (!xui_window_set_title_bar(window, &title_bar)) {
            snprintf(detail, sizeof(detail), "Could not apply the window title bar");
            goto rollback;
        }
    }
#endif
    window->setting_control = false;
    _xui_window_host_update_theme(window->host);
    _xui_window_host_sync_controls(window->host);
    _xui_window_host_redraw(window->host);
    return true;

rollback:
    rollback_layout_splitters(window, checkpoint);
    for (size_t i = 0; i < attached; ++i) {
        const xui_layout_control *control = xui_layout_control_at(window->layout, i);
        if (control) _xui_window_host_remove_control(window->host, control->widget);
    }
    xui_layout_free(window->layout);
    window->layout = NULL;
    _xui_rollback_widgets(window->ui, checkpoint);
    window->setting_control = false;
    _xui_window_host_redraw(window->host);
    return window_error(message, capacity, detail);
}

bool xui_window_defer_close(xui_window *window, bool enabled)
{
    if (xui_window_closed(window)) return false;
    _xui_window_host_defer_close(window->host, enabled);
    return true;
}

bool xui_window_closed(const xui_window *window)
{
    return !window || _xui_window_host_closed(window->host);
}

bool xui_window_step(xui_window *window, int wait_ms, char *error, size_t capacity)
{
    if (!window) return true;
    if (wait_ms < 0) return window_error(error, capacity, "Invalid timeout");
    char unused[1];
    if (!error || !capacity) { error = unused; capacity = sizeof(unused); }
    if (window->queue_failed) return window_error(error, capacity, "Could not enqueue the xui event");
    /* Return to the caller immediately when there are already events to consume. */
    if (window->first || window->splitter_changed) wait_ms = 0;
    if (!_xui_window_host_step(window->host, wait_ms, error, capacity)) return false;
    if (window->host && !window->close_reported) {
        if (window->splitter_changed) {
            window->splitter_changed = false;
            queue_event(window, XUI_WINDOW_SPLITTER_CHANGE, NULL, (xui_rect){0});
        }
        if (_xui_window_host_take_close(window->host))
            queue_event(window, XUI_WINDOW_CLOSE_REQUEST, NULL, (xui_rect){0});
        xui_rect viewport;
        if (xui_get_bounds(window->ui, XUI_ROOT, &viewport) && viewport.width > 0 && viewport.height > 0 &&
            (viewport.width != window->viewport.width || viewport.height != window->viewport.height)) {
            queue_event(window, XUI_WINDOW_RESIZE, NULL, viewport);
            window->viewport = viewport;
        }
        if (_xui_window_host_closed(window->host)) {
            queue_event(window, XUI_WINDOW_CLOSE, NULL, (xui_rect){0});
            window->close_reported = true;
        }
    }
    if (window->queue_failed) return window_error(error, capacity, "Could not enqueue the xui event");
    return true;
}

bool xui_window_poll_event(xui_window *window, xui_window_event *event)
{
    if (!window || !event) return false;
    free(window->current);
    window->current = window->first;
    if (!window->current) return false;
    const queued_event *entry = window->current;
    window->first = entry->next;
    if (!window->first) window->last = NULL;
    --window->count;
    *event = (xui_window_event){entry->kind, entry->data, entry->viewport};
    return true;
}

xui_widget_id xui_window_find(const xui_window *window, const char *id)
{
    return xui_window_closed(window) ? XUI_INVALID_WIDGET : xui_layout_find(window->layout, id);
}

xui_widget_id xui_window_find_slot(const xui_window *window, const char *id)
{
    return xui_window_closed(window) ? XUI_INVALID_WIDGET : xui_layout_find_slot(window->layout, id);
}

bool xui_window_is_slot(const xui_window *window, xui_widget_id id)
{
    if (xui_window_closed(window) || id == XUI_INVALID_WIDGET) return false;
    return xui_layout_find_slot(window->layout, xui_layout_widget_name(window->layout, id)) == id;
}

bool xui_window_size(const xui_window *window, float *width, float *height)
{
    if (xui_window_closed(window) || !width || !height) return false;
    xui_rect viewport;
    if (!xui_get_bounds(window->ui, XUI_ROOT, &viewport) || viewport.width <= 0 || viewport.height <= 0)
        viewport = window->viewport;
    *width = viewport.width;
    *height = viewport.height;
    return true;
}

bool xui_window_bounds(const xui_window *window, xui_widget_id id, xui_rect *bounds)
{
    return !xui_window_closed(window) && bounds && xui_get_bounds(window->ui, id, bounds);
}

static bool redraw(xui_window *window, bool changed)
{
    if (changed) _xui_window_host_redraw(window->host);
    return changed;
}

bool xui_window_set_bounds(xui_window *window, xui_widget_id id, xui_rect bounds)
{
    if (xui_window_closed(window) || id == XUI_ROOT || !xui_set_bounds(window->ui, id, bounds)) return false;
    _xui_window_host_sync_controls(window->host);
    return redraw(window, true);
}

bool xui_window_set_layout_insets(xui_window *window, xui_widget_id id, xui_insets insets)
{
    if (xui_window_closed(window) || !xui_set_layout_insets(window->ui, id, insets)) return false;
    layout_splitters(window);
    _xui_window_host_sync_controls(window->host);
    return redraw(window, true);
}

bool xui_window_set_color(xui_window *window, xui_widget_id id, xui_color color)
{
    if (xui_window_closed(window) || !xui_set_color(window->ui, id, color)) return false;
    if (window->ui->widgets[id].kind == PANEL) _xui_window_host_update_theme(window->host);
    return redraw(window, true);
}

bool xui_window_set_image_fit(xui_window *window, xui_widget_id id, xui_image_fit fit, bool interactive)
{
    return !xui_window_closed(window) && redraw(window, xui_set_image_fit(window->ui, id, fit, interactive));
}

bool xui_window_image_bounds(xui_window *window, xui_widget_id id, xui_rect *out)
{
    return !xui_window_closed(window) && xui_image_bounds(window->ui, id, out);
}

bool xui_window_set_image(xui_window *window, xui_widget_id id, xui_texture texture, xui_rect source)
{
    return !xui_window_closed(window) && redraw(window, xui_set_image(window->ui, id, texture, source));
}

#ifdef _WIN32
HWND xui_window_win32_edit(xui_window *window, xui_widget_id slot)
{
    return xui_window_closed(window) || !xui_window_is_slot(window, slot) ? NULL :
        _xui_window_host_win32_edit(window->host, slot);
}

xui_texture xui_window_win32_create_texture(xui_window *window, const void *rgba, size_t length,
    uint32_t width, uint32_t height, uint32_t pitch)
{
    return xui_window_closed(window) ? NULL :
        _xui_window_host_win32_create_texture(window->host, rgba, length, width, height, pitch);
}
#endif

bool xui_window_set_button_style(xui_window *window, xui_widget_id id, const xui_button_style *style)
{
    if (xui_window_closed(window) || id >= window->ui->count || window->ui->widgets[id].kind != BUTTON ||
        (style && !_xui_valid_font_size(style->text_size))) return false;
    widget *button = &window->ui->widgets[id];
    if (style) button->button_style = *style;
    button->use_theme = !style;
    return redraw(window, true);
}

bool xui_window_set_visible(xui_window *window, xui_widget_id id, bool visible)
{
    if (xui_window_closed(window) || !xui_set_visible(window->ui, id, visible)) return false;
    if (window->ui->widgets[id].flow_item) layout_splitters(window);
    _xui_window_host_sync_controls(window->host);
    return redraw(window, true);
}

bool xui_window_set_enabled(xui_window *window, xui_widget_id id, bool enabled)
{
    if (xui_window_closed(window) || !xui_set_enabled(window->ui, id, enabled)) return false;
    _xui_window_host_sync_controls(window->host);
    return redraw(window, true);
}

bool xui_window_is_enabled(const xui_window *window, xui_widget_id id)
{
    return !xui_window_closed(window) && xui_is_enabled(window->ui, id);
}

bool xui_window_focus(xui_window *window, xui_widget_id id)
{
    if (xui_window_closed(window)) return false;
    if (xui_window_is_slot(window, id)) {
        if (!_xui_window_host_focus_edit(window->host, id)) return false;
        xui_focus(window->ui, XUI_INVALID_WIDGET);
    } else {
        if (!xui_focus(window->ui, id)) return false;
        _xui_window_host_focus_canvas(window->host);
    }
    return redraw(window, true);
}

bool xui_window_has_focus(const xui_window *window, xui_widget_id id)
{
    if (xui_window_closed(window) || id == XUI_INVALID_WIDGET) return false;
    const xui_widget_id edit = _xui_window_host_focused_edit(window->host);
    return xui_window_is_slot(window, id) ? edit == id :
        edit == XUI_INVALID_WIDGET && xui_focused_widget(window->ui) == id;
}

bool xui_window_set_focus_enabled(xui_window *window, xui_widget_id id, bool enabled)
{
    return !xui_window_closed(window) && redraw(window, xui_set_focus_enabled(window->ui, id, enabled));
}

const char *xui_window_get_text(const xui_window *window, xui_widget_id id)
{
    return xui_window_closed(window) ? NULL : xui_get_text(window->ui, id);
}

bool xui_window_set_text(xui_window *window, xui_widget_id id, const char *text)
{
    return !xui_window_closed(window) && text && redraw(window, xui_set_text(window->ui, id, text));
}

bool xui_window_attach_edit(xui_window *window, xui_widget_id slot, const char *text, xui_edit_mode mode)
{
    return xui_window_attach_edit_with_options(window, slot, text, mode, NULL);
}

bool xui_window_attach_edit_with_options(xui_window *window, xui_widget_id slot, const char *text,
    xui_edit_mode mode, const xui_edit_options *options)
{
    if (options && (options->scrollbar < XUI_EDIT_SCROLLBAR_DEFAULT || options->scrollbar > XUI_EDIT_SCROLLBAR_HIDDEN ||
        (mode == XUI_EDIT_SINGLE_LINE && options->scrollbar != XUI_EDIT_SCROLLBAR_DEFAULT) ||
        (options->placeholder && (mode == XUI_EDIT_READ_ONLY || strpbrk(options->placeholder, "\r\n"))))) return false;
    return xui_window_is_slot(window, slot) && text && mode >= XUI_EDIT_SINGLE_LINE && mode <= XUI_EDIT_READ_ONLY &&
        _xui_window_host_attach_edit(window->host, slot, text, mode, options);
}

char *xui_window_get_edit_text(xui_window *window, xui_widget_id slot)
{
    return xui_window_is_slot(window, slot) ? _xui_window_host_get_edit_text(window->host, slot) : NULL;
}

bool xui_window_set_edit_borderless(xui_window *window, xui_widget_id slot, bool borderless)
{
    return xui_window_is_slot(window, slot) && _xui_window_host_edit_borderless(window->host, slot, borderless);
}

bool xui_window_set_edit_spans(xui_window *window, xui_widget_id slot, const xui_text_color_span *spans, size_t count)
{
    return xui_window_set_edit_spans_ex(window, slot, spans, count, false, NULL);
}

bool xui_window_set_edit_spans_ex(xui_window *window, xui_widget_id slot, const xui_text_color_span *spans, size_t count, bool reload, const xui_text_span *dirty)
{
    if (!xui_window_is_slot(window, slot) || count > SIZE_MAX / sizeof(*spans) || (count && !spans)) return false;
    if (dirty && (reload || dirty->start > dirty->end)) return false;
    char *text = (count || dirty) ? xui_window_get_edit_text(window, slot) : NULL;
    if ((count || dirty) && !text) return false;
    const size_t length = text ? strlen(text) : 0;
    xui_text_color_span *ranges = count ? malloc(count * sizeof(*ranges)) : NULL;
    bool ok = !count || ranges;
    size_t offset = 0, units = 0;
    xui_text_span region = {0};
    if (dirty) {
        size_t run;
        ok = ok && dirty->end <= length &&
            xui_utf8_utf16_length(text, dirty->start, &units) &&
            xui_utf8_utf16_length(text + dirty->start, dirty->end - dirty->start, &run);
        if (ok) region = (xui_text_span){units, units + run};
        offset = dirty->start;
    }
    for (size_t i = 0; ok && i < count; ++i) {
        const xui_text_span r = spans[i].range;
        size_t gap, run;
        ok = offset <= r.start && r.start < r.end && r.end <= (dirty ? dirty->end : length) &&
            xui_utf8_utf16_length(text + offset, r.start - offset, &gap) &&
            xui_utf8_utf16_length(text + r.start, r.end - r.start, &run);
        if (ok) {
            units += gap;
            ranges[i] = (xui_text_color_span){{units, units + run}, spans[i].color};
            units += run;
            offset = r.end;
        }
    }
    free(text);
    if (ok) {
        window->setting_control = true;
        ok = _xui_window_host_set_edit_spans(window->host, slot, ranges, count, reload, dirty ? &region : NULL);
        window->setting_control = false;
    }
    free(ranges);
    return ok;
}

bool xui_window_set_edit_colors(xui_window *window, xui_widget_id slot, xui_color background, xui_color text)
{
    return xui_window_is_slot(window, slot) && _xui_window_host_set_edit_colors(window->host, slot, background, text);
}

void xui_window_free_text(char *text) { free(text); }

bool xui_window_set_edit_text(xui_window *window, xui_widget_id slot, const char *text)
{
    if (!text || !xui_window_is_slot(window, slot)) return false;
    window->setting_control = true;
    const bool changed = _xui_window_host_set_edit_text(window->host, slot, text);
    window->setting_control = false;
    return changed;
}

bool xui_window_get_edit_selection(xui_window *window, xui_widget_id slot, size_t *start, size_t *end)
{
    return start && end && xui_window_is_slot(window, slot) &&
        _xui_window_host_get_edit_selection(window->host, slot, start, end);
}

bool xui_window_set_edit_selection(xui_window *window, xui_widget_id slot, size_t start, size_t end)
{
    return start <= end && xui_window_is_slot(window, slot) &&
        _xui_window_host_set_edit_selection(window->host, slot, start, end);
}

bool xui_window_replace_selection(xui_window *window, xui_widget_id slot, const char *text)
{
    if (!text || !xui_window_is_slot(window, slot)) return false;
    window->setting_control = true;
    const bool changed = _xui_window_host_replace_edit_selection(window->host, slot, text);
    window->setting_control = false;
    return changed;
}

static const xui_layout_control *find_control(const xui_window *window, xui_widget_id id)
{
    return xui_window_closed(window) ? NULL :
        xui_layout_find_control(window->layout, xui_layout_widget_name(window->layout, id));
}

xui_layout_control_type xui_window_control_type(const xui_window *window, xui_widget_id id)
{
    const xui_layout_control *control = find_control(window, id);
    return control ? control->type : XUI_LAYOUT_CONTROL_NONE;
}

xui_window_host *_xui_window_get_host(const xui_window *window)
{
    return xui_window_closed(window) ? NULL : window->host;
}

void *xui_window_native_handle(const xui_window *window)
{
    return xui_window_closed(window) ? NULL : _xui_host_native(window->host, XUI_ROOT);
}

void *xui_window_native_control(const xui_window *window, xui_widget_id id)
{
    return xui_window_closed(window) || !id || id >= window->ui->count ? NULL : _xui_host_native(window->host, id);
}

bool xui_window_set_size_limits(xui_window *window, int w, int h, int mw, int mh)
{
    return !xui_window_closed(window) && w >= 0 && h >= 0 && mw >= 0 && mh >= 0 &&
        (!mw || mw >= w) && (!mh || mh >= h) && w <= 16384 && h <= 16384 && mw <= 16384 && mh <= 16384 &&
        _xui_host_limits(window->host, w, h, mw, mh);
}

bool xui_window_set_icon(xui_window *window, void *icon)
{
    return !xui_window_closed(window) && icon && _xui_host_icon(window->host, icon);
}

bool xui_window_set_font(xui_window *window, xui_widget_id id, const char *family, float size)
{
    if (xui_window_closed(window) || id >= window->ui->count || !_xui_valid_font_size(size)) return false;
    if (xui_window_native_control(window, id)) return _xui_host_font(window->host, id, family, size);
    if (family && *family) return false;
    widget *item = &window->ui->widgets[id];
    if (item->kind == LABEL) item->text_size = size;
    else if (item->kind == BUTTON || item->tree) item->font_size = size;
    else return false;
    if (item->tree) _xui_update_tree_style(window->ui, item);
    return redraw(window, true);
}

bool xui_window_set_checkbox_colors(xui_window *window, xui_widget_id id, xui_color background, xui_color text)
{
    return !xui_window_closed(window) && xui_window_control_type(window, id) == XUI_LAYOUT_CONTROL_CHECKBOX &&
        _xui_host_checkbox_colors(window->host, id, background, text);
}

bool xui_window_set_popup_colors(xui_window *window, xui_color background, xui_color text)
{
#if defined(_WIN32) || defined(__APPLE__)
    if (xui_window_closed(window)) return false;
    window->ui->widgets[XUI_ROOT].native_background = background;
    window->ui->widgets[XUI_ROOT].native_text = text;
    _xui_window_host_update_theme(window->host);
    return true;
#else
    (void)window; (void)background; (void)text;
    return false;
#endif
}

bool xui_window_get_value(xui_window *window, xui_widget_id id, int *value)
{
    const xui_layout_control *control = find_control(window, id);
    return value && is_choice(control) && _xui_window_host_get_choice(window->host, control, value);
}

bool xui_window_set_value(xui_window *window, xui_widget_id id, int value)
{
    const xui_layout_control *control = find_control(window, id);
    if (!is_choice(control) || value < 0) return false;
    const int count = control->type == XUI_LAYOUT_CONTROL_CHECKBOX ? 1 : _xui_window_host_select_count(window->host, id);
    if (value > count) return false;
    window->setting_control = true;
    const bool changed = _xui_window_host_set_choice(window->host, control, value);
    window->setting_control = false;
    return changed;
}

int xui_window_select_count(xui_window *window, xui_widget_id id)
{
    return xui_window_control_type(window, id) == XUI_LAYOUT_CONTROL_SELECT ?
        _xui_window_host_select_count(window->host, id) : -1;
}

static void discard_select_changes(xui_window *window, xui_widget_id widget)
{
    window->last = NULL;
    queued_event **link = &window->first;
    while (*link) {
        queued_event *event = *link;
        if (event->kind == XUI_WINDOW_WIDGET && event->data.type == XUI_ACTION_CHANGE &&
            event->data.value_type == XUI_LAYOUT_CONTROL_SELECT && event->data.widget == widget) {
            *link = event->next;
            free(event);
            --window->count;
        } else {
            window->last = event;
            link = &event->next;
        }
    }
}

bool xui_window_set_items(xui_window *window, xui_widget_id id, const char *const *items, size_t count, int selected)
{
    if (xui_window_control_type(window, id) != XUI_LAYOUT_CONTROL_SELECT ||
        count > XUI_LAYOUT_MAX_SELECT_ITEMS || (count && !items) || selected < 0 || (size_t)selected > count)
        return false;
    for (size_t i = 0; i < count; ++i) if (!items[i]) return false;
    window->setting_control = true;
    const bool changed = _xui_window_host_set_select_items(window->host, id, items, count, selected);
    window->setting_control = false;
    if (changed) discard_select_changes(window, id);
    return changed;
}

bool xui_window_set_nodes(xui_window *window, xui_widget_id id, const xui_tree_node *nodes, size_t count, bool refresh)
{
    if (xui_window_closed(window)) return false;
    if (refresh) {
        const char *selection, *label;
        return xui_tree_get_selection(window->ui, id, &selection, &label) &&
            redraw(window, xui_refresh_tree_nodes(window->ui, id, nodes, count, selection));
    }
    return redraw(window, xui_set_tree_nodes(window->ui, id, nodes, count, false));
}

bool xui_window_set_tree_folder_icons(xui_window *window, xui_widget_id id, const char *const *ids, size_t count)
{
    return !xui_window_closed(window) && redraw(window, xui_tree_set_folder_icons(window->ui, id, ids, count));
}

bool xui_window_tree_node_bounds(const xui_window *window, xui_widget_id tree, const char *node, xui_rect *bounds)
{
    return !xui_window_closed(window) && xui_tree_node_bounds(window->ui, tree, node, bounds);
}

bool xui_window_attach_tree_action(xui_window *window, xui_widget_id tree, xui_widget_id button, float right)
{
    return !xui_window_closed(window) && redraw(window, xui_attach_tree_action(window->ui, tree, button, right));
}

bool xui_window_attach_node_action(xui_window *window, xui_widget_id tree, const char *node,
    xui_widget_id button, float right, bool hover_only)
{
    return !xui_window_closed(window) &&
        redraw(window, xui_attach_node_action(window->ui, tree, node, button, right, hover_only));
}

static bool update_lines(xui_window *window, xui_widget_id id, const char *const *lines, size_t count,
    bool append, size_t limit, xui_window_scroll_mode mode)
{
    if (xui_window_closed(window) || mode < XUI_WINDOW_SCROLL_TOP || mode > XUI_WINDOW_SCROLL_FOLLOW) return false;
    bool end = mode == XUI_WINDOW_SCROLL_END || (mode == XUI_WINDOW_SCROLL_FOLLOW && xui_tree_at_end(window->ui, id));
    return redraw(window, _xui_tree_lines(window->ui, id, lines, count, append, limit, end,
        !end && mode != XUI_WINDOW_SCROLL_TOP));
}

bool xui_window_set_lines(xui_window *window, xui_widget_id id, const char *const *lines, size_t count,
    xui_window_scroll_mode mode)
{
    return update_lines(window, id, lines, count, false, 0, mode);
}

bool xui_window_append_lines(xui_window *window, xui_widget_id id, const char *const *lines, size_t count,
    size_t limit, xui_window_scroll_mode mode)
{
    return update_lines(window, id, lines, count, true, limit, mode);
}

bool xui_window_patch_code_nodes(xui_window *window, xui_widget_id id, const xui_tree_node *nodes, size_t count, const xui_text_style *styles)
{
    return !xui_window_closed(window) && redraw(window, _xui_tree_patch_code(window->ui, id, nodes, count, styles));
}

bool xui_window_set_rich_nodes(xui_window *window, xui_widget_id id, const xui_tree_node *nodes, size_t count,
    const xui_text_style *styles, xui_window_scroll_mode mode)
{
    if (xui_window_closed(window) || mode < XUI_WINDOW_SCROLL_TOP || mode > XUI_WINDOW_SCROLL_FOLLOW)
        return false;
    const bool end = mode == XUI_WINDOW_SCROLL_END ||
        (mode == XUI_WINDOW_SCROLL_FOLLOW && xui_tree_at_end(window->ui, id));
    const bool preserve = mode == XUI_WINDOW_SCROLL_PRESERVE || (mode == XUI_WINDOW_SCROLL_FOLLOW && !end);
    if (!xui_set_tree_styled_nodes(window->ui, id, nodes, count, styles, preserve, end)) return false;
    if (!window->ui->widgets[id].text_layout.height) {
        const xui_text_layout layout = _xui_window_host_text_layout(window->host);
        if (!xui_tree_set_text_layout(window->ui, id, &layout)) return false;
    }
    return redraw(window, true);
}

bool xui_window_tree_at_end(const xui_window *window, xui_widget_id id)
{
    return !xui_window_closed(window) && xui_tree_at_end(window->ui, id);
}

bool xui_window_get_scroll(const xui_window *window, xui_widget_id id, float *position, float *limit)
{
    return !xui_window_closed(window) && position && limit &&
        (xui_panel_get_scroll(window->ui, id, position, limit) || xui_tree_get_scroll(window->ui, id, position, limit));
}

bool xui_window_set_scroll(xui_window *window, xui_widget_id id, float position)
{
    if (xui_window_closed(window)) return false;
    if (!xui_panel_set_scroll(window->ui, id, position))
        return redraw(window, xui_tree_set_scroll(window->ui, id, position));
    _xui_window_host_sync_controls(window->host);
    return redraw(window, true);
}

bool xui_window_get_tree_selection(const xui_window *window, xui_widget_id id, const char **node, const char **label)
{
    return !xui_window_closed(window) && node && label && xui_tree_get_selection(window->ui, id, node, label);
}

bool xui_window_set_tree_selection(xui_window *window, xui_widget_id id, const char *node)
{
    return !xui_window_closed(window) && redraw(window, xui_tree_set_selection(window->ui, id, node));
}

bool xui_window_read_tree_selection(const xui_window *window, xui_widget_id id, char **text)
{
    return !xui_window_closed(window) && text && xui_tree_read_selection(window->ui, id, text);
}

bool xui_window_set_tree_copy_enabled(xui_window *window, xui_widget_id id, bool enabled)
{
    if (xui_window_closed(window) || id >= window->ui->count || !window->ui->widgets[id].tree) return false;
    window->ui->widgets[id].tree_copy_enabled = enabled;
    return true;
}

bool xui_window_get_theme(const xui_window *window, xui_theme *theme)
{
    if (xui_window_closed(window) || !theme) return false;
    *theme = xui_get_theme(window->ui);
    return true;
}

bool xui_window_set_theme(xui_window *window, const xui_theme *theme)
{
    if (xui_window_closed(window) || !xui_set_theme(window->ui, theme)) return false;
    _xui_window_host_update_theme(window->host);
    return redraw(window, true);
}

static const xui_layout_style *find_layout_style(const xui_layout_style *styles, size_t count,
    const char *name, xui_layout_style_kind kind)
{
    const xui_layout_style *found = NULL;
    for (size_t i = 0; i < count; ++i) {
        const xui_layout_style *style = &styles[i];
        if (style->kind != kind || !style->name || strcmp(style->name, name) != 0) continue;
        if (found) return NULL;
        found = style;
    }
    return found;
}

static bool valid_layout_style(const xui_layout_style *style, widget_kind widget_type)
{
    if (!style) return false;
    if (style->kind == XUI_STYLE_BUTTON && !_xui_valid_font_size(style->value.button.text_size)) return false;
    if (style->has_radius && (style->kind == XUI_STYLE_EDIT ||
        (widget_type != PANEL && widget_type != BUTTON) || !isfinite(style->radius) || style->radius < 0))
        return false;
    if (style->label_text_size != 0 &&
        (widget_type != LABEL || !_xui_valid_font_size(style->label_text_size))) return false;
    return style->frame_width == 0 || (style->kind == XUI_STYLE_COLOR && widget_type == PANEL &&
        isfinite(style->frame_width) && style->frame_width > 0);
}

bool xui_window_apply_layout_styles(xui_window *window, const xui_layout_style *styles, size_t count,
    char *error, size_t capacity)
{
    if (xui_window_closed(window) || !window->layout || (count && !styles))
        return window_error(error, capacity, "A loaded layout and style entries are required");
    const size_t widgets = xui_layout_widget_count(window->layout);
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < widgets; ++i) {
            xui_widget_id id;
            const char *key = xui_layout_theme_at(window->layout, i, &id);
            if (!key) continue;
            const xui_layout_control *control = xui_layout_control_at(window->layout, i);
            widget *value = &window->ui->widgets[id];
            const xui_layout_style_kind kind = control && control->type == XUI_LAYOUT_CONTROL_EDIT
                ? XUI_STYLE_EDIT : value->kind == BUTTON ? XUI_STYLE_BUTTON : XUI_STYLE_COLOR;
            const xui_layout_style *style = find_layout_style(styles, count, key, kind);
            if (!pass) {
                if (valid_layout_style(style, value->kind)) continue;
                if (error && capacity) snprintf(error, capacity, "Missing, duplicate or invalid theme style '%.128s'", key);
                return false;
            }
            if (kind == XUI_STYLE_COLOR) {
                value->color = style->value.color;
                if (value->kind == PANEL) xui_panel_set_frame(window->ui, id, style->frame_width, style->frame_color);
                if (style->label_text_size > 0) value->text_size = style->label_text_size;
            } else if (kind == XUI_STYLE_BUTTON) {
                value->button_style = style->value.button;
                value->use_theme = false;
            } else if (!_xui_window_host_set_edit_colors(window->host, id, style->value.edit.background,
                style->value.edit.text)) return window_error(error, capacity, "Could not style native edit");
            if (style->has_radius) value->corner_radius = style->radius;
        }
    }
    _xui_window_host_update_theme(window->host);
    return redraw(window, true);
}

bool xui_window_set_frame_colors(xui_window *window, const xui_color *caption,
    const xui_color *text, const xui_color *border)
{
#ifdef _WIN32
    return !xui_window_closed(window) && _xui_window_host_set_frame_colors(window->host, caption, text, border);
#else
    (void)window; (void)caption; (void)text; (void)border;
    return false;
#endif
}

bool xui_window_set_title_bar(xui_window *window, const xui_window_title_bar *title_bar)
{
#if defined(_WIN32) || defined(__APPLE__)
    if (xui_window_closed(window) || !title_bar) return false;
    const xui_ui *ui = window->ui;
    const xui_widget_id drag = title_bar->drag;
    const xui_widget_id buttons[] = {title_bar->minimize, title_bar->maximize, title_bar->close};
    if (drag == XUI_ROOT || drag >= ui->count || ui->widgets[drag].kind != PANEL) return false;
    for (size_t i = 0; i < sizeof(buttons) / sizeof(*buttons); ++i) {
        if (buttons[i] >= ui->count || ui->widgets[buttons[i]].kind != BUTTON ||
            ui->widgets[buttons[i]].click) return false;
        for (size_t j = 0; j < i; ++j) if (buttons[i] == buttons[j]) return false;
    }
    return _xui_window_host_set_title_bar(window->host, title_bar);
#else
    (void)window; (void)title_bar;
    return false;
#endif
}

unsigned xui_window_primary_modifier(void)
{
#ifdef _WIN32
    return XUI_MOD_CONTROL;
#else
    return XUI_MOD_SUPER;
#endif
}

bool xui_window_push_shortcuts(xui_window *window, xui_widget_id focus)
{
    if (xui_window_closed(window)) return false;
    window_shortcut *marker = calloc(1, sizeof(*marker) + 1);
    if (!marker) return false;
    if (focus == XUI_INVALID_WIDGET) focus = _xui_window_host_focused_edit(window->host);
    if (focus == XUI_INVALID_WIDGET) focus = xui_focused_widget(window->ui);
    marker->edit = focus;
    marker->next = window->shortcuts;
    window->shortcuts = marker;
    return true;
}

bool xui_window_pop_shortcuts(xui_window *window)
{
    if (xui_window_closed(window)) return false;
    window_shortcut *marker = window->shortcuts;
    while (marker && *marker->action) marker = marker->next;
    if (!marker) return false;
    xui_widget_id focus = marker->edit;
    while (window->shortcuts != marker) {
        window_shortcut *item = window->shortcuts;
        window->shortcuts = item->next;
        free(item);
    }
    window->shortcuts = marker->next;
    free(marker);
    if (focus != XUI_INVALID_WIDGET) xui_window_focus(window, focus);
    return true;
}

bool xui_window_set_shortcut(xui_window *window, xui_key key, unsigned modifiers, const char *action, xui_widget_id edit)
{
    if (xui_window_closed(window) || (action && !*action) ||
        (edit != XUI_INVALID_WIDGET && !xui_window_is_slot(window, edit))) return false;
    window_shortcut **entry = &window->shortcuts;
    while (*entry && *(*entry)->action && ((*entry)->key != key || (*entry)->modifiers != modifiers || (*entry)->edit != edit))
        entry = &(*entry)->next;
    window_shortcut *prior = *entry && *(*entry)->action ? *entry : NULL;
    window_shortcut *next = prior ? prior->next : *entry;
    if (action) {
        const size_t size = strlen(action) + 1;
        window_shortcut *item = malloc(sizeof(*item) + size);
        if (!item) return false;
        *item = (window_shortcut){next, key, modifiers, edit};
        memcpy(item->action, action, size);
        *entry = item;
    } else {
        *entry = next;
    }
    free(prior);
    return true;
}

static bool splitter_space(const window_splitter *splitter, xui_rect *parent, float *gap, float *space)
{
    if (!xui_get_bounds(splitter->window->ui, splitter->parent, parent)) return false;
    const float extent = splitter->state.axis == XUI_SPLIT_X ? parent->width : parent->height;
    *gap = splitter->collapsed ? 0 : fminf(splitter->state.hit_size, extent);
    *space = extent - *gap;
    return true;
}

static void layout_splitters(void *context)
{
    xui_window *window = context;
    for (const window_splitter *item = window->splitters; item; item = item->next) {
        xui_rect parent;
        float gap, space;
        if (!splitter_space(item, &parent, &gap, &space)) continue;
        const float first = item->collapsed ? 0 : xui_splitter_clamp(&item->state, item->requested, space);
        if (item->state.axis == XUI_SPLIT_X) {
            xui_set_bounds(window->ui, item->first, (xui_rect){0, 0, first, parent.height});
            xui_set_bounds(window->ui, item->divider, (xui_rect){first, 0, gap, parent.height});
            xui_set_bounds(window->ui, item->second, (xui_rect){first + gap, 0, space - first, parent.height});
        } else {
            xui_set_bounds(window->ui, item->first, (xui_rect){0, 0, parent.width, first});
            xui_set_bounds(window->ui, item->divider, (xui_rect){0, first, parent.width, gap});
            xui_set_bounds(window->ui, item->second, (xui_rect){0, first + gap, parent.width, space - first});
        }
    }
}

static void apply_splitters(xui_window *window, bool notify)
{
    layout_splitters(window);
    if (notify) window->splitter_changed = true;
    _xui_window_host_sync_controls(window->host);
    _xui_window_host_redraw(window->host);
}

static void drag_splitter(void *context, xui_point point)
{
    window_splitter *item = context;
    xui_rect parent;
    float center, gap, space;
    if (item->collapsed || !xui_splitter_move(&item->state, point, &center) ||
        !splitter_space(item, &parent, &gap, &space)) return;
    const float origin = item->state.axis == XUI_SPLIT_X ? parent.x : parent.y;
    const float position = xui_splitter_clamp(&item->state, center - origin - gap / 2, space);
    if (item->requested != position) {
        item->requested = position;
        apply_splitters(item->window, true);
    }
}

bool xui_window_attach_splitter(xui_window *window, xui_widget_id divider, xui_widget_id first,
    xui_widget_id second, const xui_window_splitter *options, float position)
{
    if (xui_window_closed(window) || !options ||
        (options->axis != XUI_SPLIT_X && options->axis != XUI_SPLIT_Y) ||
        !isfinite(options->size) || options->size <= 0 ||
        !isfinite(options->first_min) || options->first_min < 0 ||
        !isfinite(options->second_min) || options->second_min < 0 ||
        !isfinite(position) || position < 0) return false;
    const xui_widget_id ids[] = {divider, first, second};
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
        if (ids[i] >= window->ui->count || ids[i] == XUI_ROOT ||
            window->ui->widgets[ids[i]].kind != PANEL || window->ui->widgets[ids[i]].flow_item ||
            xui_window_is_slot(window, ids[i])) return false;
    }
    const xui_splitter state = {.axis = options->axis, .hit_size = options->size,
        .first_min = options->first_min, .second_min = options->second_min};
    const xui_widget_id parent = window->ui->widgets[divider].parent;
    if (first == second || first == divider || second == divider ||
        window->ui->widgets[divider].first_child != XUI_INVALID_WIDGET ||
        window->ui->widgets[first].parent != parent || window->ui->widgets[second].parent != parent)
        return false;

    /* Parents precede their descendants in the widget table. */
    window_splitter **entry = &window->splitters;
    while (*entry && (*entry)->parent < parent) entry = &(*entry)->next;
    if (*entry && (*entry)->parent == parent) return false;
    window_splitter *item = malloc(sizeof(*item));
    if (!item) return false;
    *item = (window_splitter){.next = *entry, .window = window, .state = state, .parent = parent,
        .first = first, .second = second, .divider = divider, .requested = position};
    if (!_xui_window_host_attach_splitter(window->host, divider, &item->state, drag_splitter, item)) {
        free(item);
        return false;
    }
    *entry = item;
    apply_splitters(window, false);
    return true;
}

bool xui_window_set_splitter_position(xui_window *window, xui_widget_id divider, float position)
{
    if (xui_window_closed(window) || !isfinite(position) || position < 0) return false;
    for (window_splitter *item = window->splitters; item; item = item->next) {
        if (item->divider != divider) continue;
        if (item->requested == position) return true;
        item->requested = position;
        apply_splitters(window, true);
        return true;
    }
    return false;
}

bool xui_window_set_splitter_collapsed(xui_window *window, xui_widget_id divider, bool collapsed)
{
    if (xui_window_closed(window)) return false;
    for (window_splitter *item = window->splitters; item; item = item->next) {
        if (item->divider != divider) continue;
        if (item->collapsed != collapsed) {
            item->collapsed = collapsed;
            xui_set_visible(window->ui, item->first, !collapsed);
            xui_set_visible(window->ui, item->divider, !collapsed);
            apply_splitters(window, true);
        }
        return true;
    }
    return false;
}

static xui_window_result show_popup_menu(xui_window *window, xui_point point, xui_popup_alignment alignment,
    const xui_rect *anchor, const xui_popup_item *items, size_t count, size_t *selected)
{
    float width, height;
    if (!selected) return XUI_WINDOW_ERROR;
    *selected = 0;
    if (!items || !count || count > 256 || !xui_window_size(window, &width, &height) ||
        !isfinite(point.x) || point.x < 0 || point.x > width ||
        !isfinite(point.y) || point.y < 0 || point.y > height) return XUI_WINDOW_ERROR;
    for (size_t i = 0; i < count; ++i) if (items[i].label && !*items[i].label) return XUI_WINDOW_ERROR;
    return _xui_window_host_popup_menu(window->host, point, alignment, anchor, items, count, selected);
}

xui_window_result xui_window_popup_menu(xui_window *window, xui_point point, const xui_popup_item *items,
    size_t count, size_t *selected)
{
    return show_popup_menu(window, point, XUI_POPUP_ALIGN_LEFT, NULL, items, count, selected);
}

xui_window_result xui_window_popup_menu_at(xui_window *window, xui_widget_id widget, xui_popup_alignment alignment,
    const xui_popup_item *items, size_t count, size_t *selected)
{
    if (selected) *selected = 0;
    xui_rect bounds;
    if (xui_window_closed(window) || (alignment != XUI_POPUP_ALIGN_LEFT && alignment != XUI_POPUP_ALIGN_RIGHT) ||
        !xui_get_visible_bounds(window->ui, widget, &bounds) || bounds.width <= 0 || bounds.height <= 0)
        return XUI_WINDOW_ERROR;
    const float x = alignment == XUI_POPUP_ALIGN_RIGHT ? bounds.x + bounds.width : bounds.x;
    return show_popup_menu(window, (xui_point){x, bounds.y + bounds.height}, alignment, &bounds, items, count, selected);
}

xui_window_result xui_window_pick_path(xui_window *window, xui_dialog_kind kind,
    const xui_dialog_options *options, char **path, char *error, size_t capacity)
{
    if (path) *path = NULL;
    if (xui_window_closed(window) || !path || kind < XUI_DIALOG_OPEN || kind > XUI_DIALOG_FOLDER) {
        window_error(error, capacity, "The xui window is closed or the file dialog arguments are invalid");
        return XUI_WINDOW_ERROR;
    }
    char unused[1];
    if (!error || !capacity) { error = unused; capacity = sizeof(unused); }
    const xui_dialog_options defaults = {0};
    return _xui_window_host_pick_path(window->host, kind, options ? options : &defaults, path, error, capacity);
}

xui_window_result xui_window_get_clipboard(xui_window *window, char **text)
{
    if (!text) return XUI_WINDOW_ERROR;
    *text = NULL;
    if (xui_window_closed(window)) return XUI_WINDOW_ERROR;
    const xui_window_result result = _xui_window_host_read_clipboard(window->host, text);
    if (result == XUI_WINDOW_OK) {
        char *out = *text;
        for (const char *in = *text; *in; ++in) {
            if (*in != '\r' || in[1] != '\n') *out++ = *in;
        }
        *out = '\0';
    }
    return result;
}

bool xui_window_set_clipboard(xui_window *window, const char *text)
{
    return !xui_window_closed(window) && text && _xui_window_host_write_clipboard(window->host, text);
}
