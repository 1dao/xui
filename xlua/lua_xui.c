#if defined(XUI_USE_SYSTEM_LUA)
#include "lua.h"
#include "lauxlib.h"
#else
#ifdef _WIN32
#define LUA_BUILD_AS_DLL
#endif
#include "minilua.h"
#endif

#include "layout.h"
#include "lua_xui_host.h"
#include "ui.inl"
#include "utils.h"

#include <float.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char window_type[] = "xui.window";
static const char widget_type[] = "xui.widget";

typedef enum { EVENT_WIDGET, EVENT_RESIZE, EVENT_CLOSE, EVENT_SHORTCUT, EVENT_CONTEXT_MENU } queued_event_kind;

typedef struct lua_shortcut {
    struct lua_shortcut *next;
    xui_key key;
    unsigned modifiers;
    xui_widget_id edit;
    char action[];
} lua_shortcut;

typedef struct queued_event {
    struct queued_event *next;
    queued_event_kind kind;
    xui_layout_event data;
    xui_rect viewport;
    char strings[];
} queued_event;

typedef struct lua_splitter lua_splitter;

typedef struct {
    xui_ui *ui;
    xui_layout *layout;
    xui_lua_host *host;
    queued_event *first, *last;
    lua_shortcut *shortcuts;
    lua_splitter *splitters;
    size_t count;
    xui_rect viewport;
    bool queue_failed;
    bool setting_control;
    bool close_reported;
} lua_window;

struct lua_splitter {
    lua_splitter *next;
    lua_window *window;
    xui_splitter state;
    xui_widget_id parent, first, second, divider;
    float requested;
};

typedef struct {
    xui_widget_id id;
    bool slot;
    const xui_layout_control *control;
} lua_widget;

static void enqueue_control(void *context, xui_widget_id slot, bool submit);
static bool enqueue_shortcut(void *context, const xui_input_event *key, xui_widget_id edit);
static void layout_splitters(void *context);
static void enqueue_context_menu(void *context, xui_point point);

static int fail(lua_State *L, const char *message)
{
    lua_pushnil(L);
    lua_pushstring(L, message);
    return 2;
}

static void cleanup(lua_window *window)
{
    xui_lua_host_destroy(window->host);
    xui_layout_free(window->layout);
    xui_destroy(window->ui);
    while (window->first) {
        queued_event *event = window->first;
        window->first = event->next;
        free(event);
    }
    while (window->shortcuts) {
        lua_shortcut *shortcut = window->shortcuts;
        window->shortcuts = shortcut->next;
        free(shortcut);
    }
    while (window->splitters) {
        lua_splitter *splitter = window->splitters;
        window->splitters = splitter->next;
        free(splitter);
    }
    memset(window, 0, sizeof(*window));
}

static const char *c_string(lua_State *L, int index)
{
    size_t length;
    const char *text = luaL_checklstring(L, index, &length);
    luaL_argcheck(L, !memchr(text, '\0', length), index, "embedded NUL");
    return text;
}

static lua_window *get_window(lua_State *L) { return luaL_checkudata(L, 1, window_type); }

static lua_Integer window_dimension(lua_State *L, int index, const char *name)
{
    const bool options = lua_istable(L, 1);
    if (options) lua_getfield(L, 1, name);
    int integer;
    const lua_Integer value = lua_tointegerx(L, options ? -1 : index, &integer);
    if (options) lua_pop(L, 1);
    if (!integer || value < 1 || value > 16384)
        luaL_argerror(L, options ? 1 : index, lua_pushfstring(L, "%s must be an integer from 1 to 16384", name));
    return value;
}

static int open_window(lua_State *L)
{
    const lua_Integer width = window_dimension(L, 1, "width");
    const lua_Integer height = window_dimension(L, 2, "height");
    int title_index = 3;
    if (lua_istable(L, 1)) {
        lua_getfield(L, 1, "title");
        title_index = lua_gettop(L);
    }
    const char *title = lua_isnoneornil(L, title_index) ? "xui" : c_string(L, title_index);
    lua_window *window = lua_newuserdatauv(L, sizeof(*window), 0);
    memset(window, 0, sizeof(*window));
    luaL_setmetatable(L, window_type);
    window->ui = xui_create((xui_color){20, 27, 39, 255});
    window->host = window->ui
        ? xui_lua_host_create(window->ui, (int)width, (int)height, title,
            enqueue_control, enqueue_shortcut, layout_splitters, enqueue_context_menu, window) : NULL;
    if (!window->host) {
        cleanup(window);
        return fail(L, "Could not initialize the xui window and renderer");
    }
    xui_get_bounds(window->ui, XUI_ROOT, &window->viewport);
    return 1;
}

static bool accept_event(void *context, xui_action_source source, xui_action_event type, const char *name)
{
    (void)context; (void)type; (void)name;
    return source != XUI_ACTION_C;
}

static void queue_event(lua_window *window, queued_event_kind kind, const xui_layout_event *data,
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
    queue_event(context, EVENT_WIDGET, data, (xui_rect){0});
}

static void enqueue_context_menu(void *context, xui_point point)
{
    queue_event(context, EVENT_CONTEXT_MENU, NULL, (xui_rect){.x = point.x, .y = point.y});
}

static bool enqueue_shortcut(void *context, const xui_input_event *key, xui_widget_id edit)
{
    lua_window *window = context;
    const lua_shortcut *match = NULL;
    for (const lua_shortcut *item = window->shortcuts; item; item = item->next) {
        if (item->key != key->data.key.code || item->modifiers != key->modifiers) continue;
        if (item->edit == XUI_INVALID_WIDGET) match = item;
        else if (item->edit == edit) {
            match = item;
            break;
        }
    }
    if (!match) return false;
    if (!key->data.key.repeat) {
        const xui_layout_event data = {.name = match->action,
            .id = edit != XUI_INVALID_WIDGET ? xui_layout_widget_name(window->layout, edit) : NULL};
        queue_event(window, EVENT_SHORTCUT, &data, (xui_rect){0});
    }
    return true;
}

static bool is_choice(const xui_layout_control *control)
{
    return control && (control->type == XUI_LAYOUT_CONTROL_CHECKBOX || control->type == XUI_LAYOUT_CONTROL_SELECT);
}

static void enqueue_control(void *context, xui_widget_id slot, bool submit)
{
    lua_window *window = context;
    if (window->setting_control || !xui_is_enabled(window->ui, slot)) return;
    const char *id = xui_layout_widget_name(window->layout, slot);
    if (!id) return;
    xui_layout_event event = {
        .type = submit ? XUI_ACTION_SUBMIT : XUI_ACTION_CHANGE, .source = XUI_ACTION_LUA,
        .widget = slot, .id = id,
    };
    const xui_layout_control *control = xui_layout_find_control(window->layout, id);
    if (is_choice(control)) {
        event.value_type = control->type;
        if (xui_lua_host_get_choice(window->host, control, &event.value)) enqueue_event(window, &event);
        else window->queue_failed = true;
        return;
    }
    char *text = xui_lua_host_get_edit_text(window->host, slot);
    if (!text) {
        window->queue_failed = true;
        return;
    }
    event.text = text;
    enqueue_event(window, &event);
    free(text);
}

static int load_layout(lua_State *L)
{
    lua_window *window = get_window(L);
    size_t length;
    const char *json = luaL_checklstring(L, 2, &length);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (window->layout) return fail(L, "This window already has a layout");
    const xui_layout_events events = {accept_event, enqueue_event, window};
    xui_layout_error error = {0};
    const size_t checkpoint = _xui_widget_checkpoint(window->ui);
    window->layout = xui_layout_load_events(window->ui, XUI_ROOT, json, length, &events, &error);
    if (!window->layout) return fail(L, error.message[0] ? error.message : "Could not load the xui layout");
    const size_t count = xui_layout_widget_count(window->layout);
    window->setting_control = true;
    for (size_t i = 0; i < count; ++i) {
        const xui_layout_control *control = xui_layout_control_at(window->layout, i);
        if (!control) continue;
        const bool attached = control->type == XUI_LAYOUT_CONTROL_EDIT
            ? xui_lua_host_attach_edit(window->host, control->widget, control->text, control->mode)
            : xui_lua_host_attach_choice(window->host, control);
        if (!attached) {
            /* Native controls must be detached before their slot widgets are discarded. */
            char message[168];
            snprintf(message, sizeof(message), "Could not attach native control '%.128s'", control->id);
            for (size_t j = 0; j < i; ++j) {
                const xui_layout_control *prior = xui_layout_control_at(window->layout, j);
                if (prior) xui_lua_host_remove_control(window->host, prior->widget);
            }
            xui_layout_free(window->layout);
            window->layout = NULL;
            _xui_rollback_widgets(window->ui, checkpoint);
            window->setting_control = false;
            xui_lua_host_redraw(window->host);
            return fail(L, message);
        }
    }
    window->setting_control = false;
    xui_lua_host_redraw(window->host);
    lua_pushboolean(L, true);
    return 1;
}

static bool set_widget_text(lua_window *window, xui_widget_id id, const char *text)
{
    const bool changed = xui_set_text(window->ui, id, text);
    if (changed) xui_lua_host_redraw(window->host);
    return changed;
}

static int set_text(lua_State *L)
{
    lua_window *window = get_window(L);
    const char *id = c_string(L, 2);
    const char *text = c_string(L, 3);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    lua_pushboolean(L, set_widget_text(window, xui_layout_find(window->layout, id), text));
    return 1;
}

static int find_widget(lua_State *L)
{
    lua_window *window = get_window(L);
    const char *name = c_string(L, 2);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    const xui_widget_id id = xui_layout_find(window->layout, name);
    if (id == XUI_INVALID_WIDGET) return 0;
    lua_widget *widget = lua_newuserdatauv(L, sizeof(*widget), 1);
    *widget = (lua_widget){id, xui_layout_find_slot(window->layout, name) == id,
        xui_layout_find_control(window->layout, name)};
    luaL_setmetatable(L, widget_type);
    lua_pushvalue(L, 1);
    lua_setiuservalue(L, -2, 1);
    return 1;
}

static lua_window *widget_window(lua_State *L, lua_widget *widget)
{
    const lua_widget *handle = luaL_checkudata(L, 1, widget_type);
    *widget = *handle;
    lua_getiuservalue(L, 1, 1);
    lua_window *window = luaL_checkudata(L, -1, window_type);
    lua_pop(L, 1);
    return window;
}

static int widget_bounds(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    xui_rect rect;
    if (!xui_get_bounds(window->ui, widget.id, &rect)) return fail(L, "The widget has no bounds");
    lua_pushnumber(L, rect.x);
    lua_pushnumber(L, rect.y);
    lua_pushnumber(L, rect.width);
    lua_pushnumber(L, rect.height);
    return 4;
}

static int widget_set_visible(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    luaL_checktype(L, 2, LUA_TBOOLEAN);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!xui_set_visible(window->ui, widget.id, lua_toboolean(L, 2))) return fail(L, "Could not change widget visibility");
    xui_lua_host_sync_controls(window->host);
    xui_lua_host_redraw(window->host);
    lua_pushboolean(L, true);
    return 1;
}

static int widget_focus(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (widget.slot) {
        if (!xui_lua_host_focus_edit(window->host, widget.id)) return fail(L, "The native edit cannot receive focus");
        xui_focus(window->ui, XUI_INVALID_WIDGET);
    } else {
        if (!xui_focus(window->ui, widget.id)) return fail(L, "The widget cannot receive UI focus");
        xui_lua_host_focus_canvas(window->host);
    }
    xui_lua_host_redraw(window->host);
    lua_pushboolean(L, true);
    return 1;
}

static int widget_has_focus(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    const xui_widget_id edit = xui_lua_host_focused_edit(window->host);
    lua_pushboolean(L, widget.slot ? edit == widget.id :
        edit == XUI_INVALID_WIDGET && xui_focused_widget(window->ui) == widget.id);
    return 1;
}

static int widget_set_focus_enabled(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    luaL_checktype(L, 2, LUA_TBOOLEAN);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!xui_set_focus_enabled(window->ui, widget.id, lua_toboolean(L, 2)))
        return fail(L, "Could not change widget focus behavior");
    xui_lua_host_redraw(window->host);
    lua_pushboolean(L, true);
    return 1;
}

static int widget_set_enabled(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    luaL_checktype(L, 2, LUA_TBOOLEAN);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!xui_set_enabled(window->ui, widget.id, lua_toboolean(L, 2))) return fail(L, "Could not change widget enabled state");
    xui_lua_host_sync_controls(window->host);
    xui_lua_host_redraw(window->host);
    lua_pushboolean(L, true);
    return 1;
}

static int widget_is_enabled(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    lua_pushboolean(L, xui_is_enabled(window->ui, widget.id));
    return 1;
}

static bool splitter_space(const lua_splitter *splitter, xui_rect *parent, float *gap, float *space)
{
    if (!xui_get_bounds(splitter->window->ui, splitter->parent, parent)) return false;
    const float extent = splitter->state.axis == XUI_SPLIT_X ? parent->width : parent->height;
    *gap = fminf(splitter->state.hit_size, extent);
    *space = extent - *gap;
    return true;
}

static void layout_splitters(void *context)
{
    lua_window *window = context;
    for (const lua_splitter *item = window->splitters; item; item = item->next) {
        xui_rect parent;
        float gap, space;
        if (!splitter_space(item, &parent, &gap, &space)) continue;
        const float first = xui_splitter_clamp(&item->state, item->requested, space);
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

static void apply_splitters(lua_window *window)
{
    layout_splitters(window);
    xui_lua_host_sync_controls(window->host);
    xui_lua_host_redraw(window->host);
}

static void drag_splitter(void *context, xui_point point)
{
    lua_splitter *item = context;
    xui_rect parent;
    float center, gap, space;
    if (!xui_splitter_move(&item->state, point, &center) ||
        !splitter_space(item, &parent, &gap, &space)) return;
    const float origin = item->state.axis == XUI_SPLIT_X ? parent.x : parent.y;
    const float position = xui_splitter_clamp(&item->state, center - origin - gap / 2, space);
    if (item->requested != position) {
        item->requested = position;
        apply_splitters(item->window);
    }
}

static float splitter_option(lua_State *L, const char *key, float fallback)
{
    if (lua_isnoneornil(L, 5)) return fallback;
    lua_getfield(L, 5, key);
    const float value = (float)luaL_optnumber(L, -1, fallback);
    luaL_argcheck(L, isfinite(value) && value >= 0, 5, key);
    lua_pop(L, 1);
    return value;
}

static int attach_splitter(lua_State *L)
{
    static const char *const axes[] = {"x", "y", NULL};
    lua_window *window = get_window(L);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    xui_widget_id ids[3];
    for (int i = 0; i < 3; ++i) {
        const char *name = c_string(L, i + 2);
        ids[i] = xui_layout_find(window->layout, name);
        if (ids[i] == XUI_INVALID_WIDGET || window->ui->widgets[ids[i]].kind != PANEL ||
            xui_layout_find_slot(window->layout, name) == ids[i]) return fail(L, "Expected a layout panel");
    }
    const xui_widget_id divider = ids[0], first = ids[1], second = ids[2];
    const xui_widget_id parent = window->ui->widgets[divider].parent;
    if (first == second || first == divider || second == divider ||
        window->ui->widgets[divider].first_child != XUI_INVALID_WIDGET ||
        window->ui->widgets[first].parent != parent || window->ui->widgets[second].parent != parent)
        return fail(L, "Expected distinct sibling panels and an empty divider");

    /* Parents precede their descendants in the widget table. */
    lua_splitter **entry = &window->splitters;
    while (*entry && (*entry)->parent < parent) entry = &(*entry)->next;
    if (*entry && (*entry)->parent == parent) return fail(L, "This parent already has a splitter");
    xui_splitter state = {.axis = XUI_SPLIT_X};
    if (!lua_isnoneornil(L, 5)) {
        luaL_checktype(L, 5, LUA_TTABLE);
        lua_getfield(L, 5, "axis");
        state.axis = luaL_checkoption(L, -1, "x", axes) ? XUI_SPLIT_Y : XUI_SPLIT_X;
        lua_pop(L, 1);
    }
    state.hit_size = splitter_option(L, "size", 8);
    luaL_argcheck(L, state.hit_size > 0, 5, "size must be positive");
    state.first_min = splitter_option(L, "first_min", 0);
    state.second_min = splitter_option(L, "second_min", 0);
    const xui_rect bounds = window->ui->widgets[first].bounds;
    const float position = splitter_option(L, "position", state.axis == XUI_SPLIT_X ? bounds.width : bounds.height);

    lua_splitter *item = malloc(sizeof(*item));
    if (!item) return fail(L, "Could not allocate splitter");
    *item = (lua_splitter){.next = *entry, .window = window, .state = state, .parent = parent,
        .first = first, .second = second, .divider = divider, .requested = position};
    if (!xui_lua_host_attach_splitter(window->host, divider, &item->state, drag_splitter, item)) {
        free(item);
        return fail(L, "Could not attach splitter");
    }
    *entry = item;
    apply_splitters(window);
    lua_pushboolean(L, true);
    return 1;
}

static int set_splitter_position(lua_State *L)
{
    lua_window *window = get_window(L);
    const char *name = c_string(L, 2);
    const float position = (float)luaL_checknumber(L, 3);
    luaL_argcheck(L, isfinite(position) && position >= 0, 3, "invalid splitter position");
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    const xui_widget_id divider = xui_layout_find(window->layout, name);
    for (lua_splitter *item = window->splitters; item; item = item->next) {
        if (item->divider != divider) continue;
        item->requested = position;
        apply_splitters(window);
        lua_pushboolean(L, true);
        return 1;
    }
    return fail(L, "Unknown splitter");
}

typedef enum {
    TREE_REPLACE, TREE_REFRESH, TREE_RICH_TOP, TREE_RICH_END, TREE_RICH_PRESERVE, TREE_RICH_FOLLOW,
} tree_update;

static void raw_field(lua_State *L, int index, const char *key)
{
    index = lua_absindex(L, index);
    lua_pushstring(L, key);
    lua_rawget(L, index);
}

static void read_rich_row(lua_State *L, xui_text_style *style, int keep, lua_Integer key, int arg)
{
    static const char *const kinds[] = {"paragraph", "heading", "list", "quote", "rule", "code", NULL};
    *style = (xui_text_style){0};
    const int row = lua_gettop(L);
    raw_field(L, row, "kind");
    style->kind = (xui_text_block_kind)luaL_checkoption(L, -1, "paragraph", kinds);
    lua_pop(L, 1);
    raw_field(L, row, "heading");
    const lua_Integer heading = luaL_optinteger(L, -1, style->kind == XUI_TEXT_HEADING ? 1 : 0);
    luaL_argcheck(L, heading >= 0 && heading <= 6, arg, "invalid heading level");
    style->heading = (unsigned)heading;
    lua_pop(L, 1);
    raw_field(L, row, "language");
    if (!lua_isnil(L, -1)) {
        luaL_argcheck(L, lua_type(L, -1) == LUA_TSTRING, arg, "expected a string code language");
        style->language = c_string(L, -1);
    }
    lua_pop(L, 1);
    raw_field(L, row, "bubble");
    luaL_argcheck(L, lua_isnil(L, -1) || lua_isboolean(L, -1), arg, "expected a boolean bubble value");
    style->bubble = lua_toboolean(L, -1);
    lua_pop(L, 1);
    raw_field(L, row, "bold");
    if (!lua_isnil(L, -1)) {
        luaL_argcheck(L, lua_istable(L, -1), arg, "expected an array of bold spans");
        const int table = lua_gettop(L);
        const size_t count = lua_rawlen(L, table);
        luaL_argcheck(L, count <= 65536, arg, "too many bold spans");
        if (count) {
            xui_text_span *spans = lua_newuserdatauv(L, count * sizeof(*spans), 0);
            lua_rawseti(L, keep, key);
            for (size_t i = 0; i < count; ++i) {
                lua_rawgeti(L, table, (lua_Integer)i + 1);
                luaL_argcheck(L, lua_istable(L, -1), arg, "expected a bold span pair");
                lua_rawgeti(L, -1, 1);
                lua_rawgeti(L, -2, 2);
                const lua_Integer start = luaL_checkinteger(L, -2);
                const lua_Integer end = luaL_checkinteger(L, -1);
                luaL_argcheck(L, start >= 0 && end > start && (uint64_t)end <= SIZE_MAX, arg, "invalid bold span");
                spans[i] = (xui_text_span){(size_t)start, (size_t)end};
                lua_pop(L, 3);
            }
            style->bold = spans;
            style->bold_count = count;
        }
    }
    lua_pop(L, 1);
}

static int apply_tree_nodes(lua_State *L, lua_window *window, xui_widget_id widget, int index, tree_update update)
{
    luaL_checktype(L, index, LUA_TTABLE);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    const size_t count = lua_rawlen(L, index);
    luaL_argcheck(L, count <= 65536, index, "too many tree nodes");
    const bool rich = update >= TREE_RICH_TOP;
    xui_tree_node *nodes = count ? lua_newuserdatauv(L, count * sizeof(*nodes), 0) : NULL;
    xui_text_style *styles = rich && count ? lua_newuserdatauv(L, count * sizeof(*styles), 0) : NULL;
    // Keep the source nodes alive even if the caller supplied a weak table.
    lua_createtable(L, (int)count, 0);
    const int source = lua_gettop(L);
    for (size_t i = 0; i < count; ++i) {
        lua_rawgeti(L, index, (lua_Integer)i + 1);
        luaL_argcheck(L, lua_istable(L, -1), index, "expected a tree node table");
        lua_pushvalue(L, -1);
        lua_rawseti(L, source, (lua_Integer)i + 1);

        lua_pushliteral(L, "id");
        lua_rawget(L, -2);
        luaL_argcheck(L, lua_type(L, -1) == LUA_TSTRING, index, "expected a string node id");
        nodes[i].id = c_string(L, -1);
        lua_pop(L, 1);

        lua_pushliteral(L, "label");
        lua_rawget(L, -2);
        luaL_argcheck(L, lua_type(L, -1) == LUA_TSTRING, index, "expected a string node label");
        nodes[i].label = c_string(L, -1);
        lua_pop(L, 1);

        lua_pushliteral(L, "depth");
        lua_rawget(L, -2);
        luaL_argcheck(L, lua_isnil(L, -1) || lua_isinteger(L, -1), index, "expected an integer node depth");
        const lua_Integer depth = lua_tointeger(L, -1);
        luaL_argcheck(L, depth >= 0 && depth <= (lua_Integer)i, index, "invalid node depth");
        nodes[i].depth = (size_t)depth;
        lua_pop(L, 1);

        lua_pushliteral(L, "expanded");
        lua_rawget(L, -2);
        luaL_argcheck(L, lua_isnil(L, -1) || lua_isboolean(L, -1), index, "expected a boolean expanded value");
        nodes[i].expanded = lua_toboolean(L, -1);
        lua_pop(L, 1);
        if (rich) read_rich_row(L, &styles[i], source, (lua_Integer)(count + i + 1), index);
        lua_pop(L, 1);
    }

    bool changed;
    if (rich) {
        const bool end = update == TREE_RICH_END ||
            (update == TREE_RICH_FOLLOW && xui_tree_at_end(window->ui, widget));
        const bool preserve = update == TREE_RICH_PRESERVE || (update == TREE_RICH_FOLLOW && !end);
        changed = xui_set_tree_styled_nodes(window->ui, widget, nodes, count, styles, preserve, end);
        if (changed && !window->ui->widgets[widget].text_layout.height) {
            const xui_text_layout layout = xui_lua_host_text_layout(window->host);
            changed = xui_tree_set_text_layout(window->ui, widget, &layout);
        }
    } else if (update == TREE_REFRESH) {
        const char *selection, *label;
        changed = xui_tree_get_selection(window->ui, widget, &selection, &label) &&
            xui_refresh_tree_nodes(window->ui, widget, nodes, count, selection);
    } else {
        changed = xui_set_tree_nodes(window->ui, widget, nodes, count, false);
    }
    if (!changed) return fail(L, "Could not set xui tree nodes");
    xui_lua_host_redraw(window->host);
    lua_pushboolean(L, true);
    return 1;
}

static int set_tree_nodes(lua_State *L)
{
    lua_window *window = get_window(L);
    const char *id = c_string(L, 2);
    return apply_tree_nodes(L, window, xui_layout_find(window->layout, id), 3, TREE_REPLACE);
}

static int widget_set_nodes(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    return apply_tree_nodes(L, window, widget.id, 2, TREE_REPLACE);
}

static int widget_refresh_nodes(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    return apply_tree_nodes(L, window, widget.id, 2, TREE_REFRESH);
}

static int widget_set_rich_nodes(lua_State *L)
{
    static const char *const modes[] = {"top", "end", "preserve", "follow", NULL};
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    const tree_update update = (tree_update)(TREE_RICH_TOP + luaL_checkoption(L, 3, "follow", modes));
    return apply_tree_nodes(L, window, widget.id, 2, update);
}

static int widget_scroll_position(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    float position, limit;
    if (!xui_tree_get_scroll(window->ui, widget.id, &position, &limit))
        return fail(L, "The widget has no tree viewport");
    lua_pushnumber(L, position);
    lua_pushnumber(L, limit);
    return 2;
}

static int widget_scroll_to(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    const lua_Number position = luaL_checknumber(L, 2);
    luaL_argcheck(L, isfinite(position) && position >= -FLT_MAX && position <= FLT_MAX, 2, "invalid scroll position");
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!xui_tree_set_scroll(window->ui, widget.id, (float)position)) return fail(L, "The widget has no tree viewport");
    xui_lua_host_redraw(window->host);
    lua_pushboolean(L, true);
    return 1;
}

static int widget_get_selected_text(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!window->ui->widgets[widget.id].tree) return fail(L, "The widget is not a tree");
    char *text;
    if (!xui_tree_read_selection(window->ui, widget.id, &text)) return fail(L, "Could not read the tree text selection");
    lua_pushstring(L, text);
    free(text);
    return 1;
}

static int widget_get_selection(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    const char *id, *label;
    if (!xui_tree_get_selection(window->ui, widget.id, &id, &label)) return fail(L, "The widget is not a tree");
    if (!id) return 0;
    lua_pushstring(L, id);
    lua_pushstring(L, label);
    return 2;
}

static int widget_set_selection(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    const char *id = lua_isnoneornil(L, 2) ? NULL : c_string(L, 2);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!xui_tree_set_selection(window->ui, widget.id, id)) return fail(L, "Could not select the xui tree node");
    xui_lua_host_redraw(window->host);
    lua_pushboolean(L, true);
    return 1;
}

static int attach_slot_edit(lua_State *L, lua_window *window, xui_widget_id slot, int text_index)
{
    static const char *const modes[] = {"single_line", "multiline", "read_only", NULL};
    const char *text = lua_isnoneornil(L, text_index) ? "" : c_string(L, text_index);
    const xui_edit_mode mode = (xui_edit_mode)luaL_checkoption(L, text_index + 1, "single_line", modes);
    luaL_argcheck(L, mode != XUI_EDIT_SINGLE_LINE || !strpbrk(text, "\r\n"), text_index, "expected single-line text");
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (slot == XUI_INVALID_WIDGET || !xui_lua_host_attach_edit(window->host, slot, text, mode))
        return fail(L, "Could not attach an edit to the xui slot");
    lua_pushboolean(L, true);
    return 1;
}

static int attach_edit(lua_State *L)
{
    lua_window *window = get_window(L);
    const char *id = c_string(L, 2);
    return attach_slot_edit(L, window, xui_layout_find_slot(window->layout, id), 3);
}

static int widget_attach_edit(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    return attach_slot_edit(L, window, widget.slot ? widget.id : XUI_INVALID_WIDGET, 2);
}

static int read_slot_edit(lua_State *L, lua_window *window, xui_widget_id slot)
{
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    char *text = slot == XUI_INVALID_WIDGET ? NULL : xui_lua_host_get_edit_text(window->host, slot);
    if (!text) return fail(L, "Could not read the xui slot edit");
    lua_pushstring(L, text);
    free(text);
    return 1;
}

static int get_edit_text(lua_State *L)
{
    lua_window *window = get_window(L);
    const char *id = c_string(L, 2);
    return read_slot_edit(L, window, xui_layout_find_slot(window->layout, id));
}

static int write_slot_edit(lua_State *L, lua_window *window, xui_widget_id slot, const char *text)
{
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    window->setting_control = true;
    const bool changed = slot != XUI_INVALID_WIDGET && xui_lua_host_set_edit_text(window->host, slot, text);
    window->setting_control = false;
    if (!changed)
        return fail(L, "Could not update the xui slot edit");
    lua_pushboolean(L, true);
    return 1;
}

static int set_edit_text(lua_State *L)
{
    lua_window *window = get_window(L);
    const char *id = c_string(L, 2);
    const char *text = c_string(L, 3);
    return write_slot_edit(L, window, xui_layout_find_slot(window->layout, id), text);
}

static int widget_get_text(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (widget.slot) return read_slot_edit(L, window, widget.id);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    const char *text = xui_get_text(window->ui, widget.id);
    if (!text) return fail(L, "The widget does not have text");
    lua_pushstring(L, text);
    return 1;
}

static int widget_set_text(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    const char *text = c_string(L, 2);
    if (widget.slot) return write_slot_edit(L, window, widget.id, text);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!set_widget_text(window, widget.id, text)) return fail(L, "Could not set the widget text");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_get_edit_selection(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    size_t start, end;
    if (!widget.slot || !xui_lua_host_get_edit_selection(window->host, widget.id, &start, &end))
        return fail(L, "Could not read the native edit selection");
    lua_pushinteger(L, (lua_Integer)start);
    lua_pushinteger(L, (lua_Integer)end);
    return 2;
}

static int widget_set_edit_selection(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    const lua_Integer start = luaL_checkinteger(L, 2);
    const lua_Integer end = luaL_optinteger(L, 3, start);
    luaL_argcheck(L, start >= 0 && (lua_Unsigned)start <= SIZE_MAX, 2, "invalid selection start");
    luaL_argcheck(L, end >= start && (lua_Unsigned)end <= SIZE_MAX, 3, "invalid selection end");
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!widget.slot || !xui_lua_host_set_edit_selection(window->host, widget.id, (size_t)start, (size_t)end))
        return fail(L, "Could not set the native edit selection");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_replace_selection(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    const char *text = c_string(L, 2);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    window->setting_control = true;
    const bool changed = widget.slot && xui_lua_host_replace_edit_selection(window->host, widget.id, text);
    window->setting_control = false;
    if (!changed) return fail(L, "Could not replace the native edit selection");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_get_value(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!is_choice(widget.control)) return fail(L, "The widget has no choice value");
    int value;
    if (!xui_lua_host_get_choice(window->host, widget.control, &value)) return fail(L, "Could not read the choice value");
    if (widget.control->type == XUI_LAYOUT_CONTROL_CHECKBOX) lua_pushboolean(L, value);
    else lua_pushinteger(L, value);
    return 1;
}

static int widget_set_value(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!is_choice(widget.control)) return fail(L, "The widget has no choice value");
    int value;
    if (widget.control->type == XUI_LAYOUT_CONTROL_CHECKBOX) {
        luaL_checktype(L, 2, LUA_TBOOLEAN);
        value = lua_toboolean(L, 2);
    } else {
        const lua_Integer index = luaL_checkinteger(L, 2);
        const int count = xui_lua_host_select_count(window->host, widget.id);
        if (count < 0) return fail(L, "Could not read the select items");
        luaL_argcheck(L, index >= 0 && index <= count, 2, "index out of range");
        value = (int)index;
    }
    window->setting_control = true;
    const bool changed = xui_lua_host_set_choice(window->host, widget.control, value);
    window->setting_control = false;
    if (!changed) return fail(L, "Could not set the choice value");
    lua_pushboolean(L, true);
    return 1;
}

static void discard_select_changes(lua_window *window, xui_widget_id widget)
{
    window->last = NULL;
    queued_event **link = &window->first;
    while (*link) {
        queued_event *event = *link;
        if (event->kind == EVENT_WIDGET && event->data.type == XUI_ACTION_CHANGE &&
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

static int widget_set_items(lua_State *L)
{
    lua_widget widget;
    lua_window *window = widget_window(L, &widget);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!widget.control || widget.control->type != XUI_LAYOUT_CONTROL_SELECT)
        return fail(L, "The widget is not a select");
    luaL_checktype(L, 2, LUA_TTABLE);
    const lua_Unsigned count = lua_rawlen(L, 2);
    luaL_argcheck(L, count <= XUI_LAYOUT_MAX_SELECT_ITEMS, 2, "too many select items");
    const lua_Integer selected = luaL_optinteger(L, 3, 0);
    luaL_argcheck(L, selected >= 0 && (lua_Unsigned)selected <= count, 3, "index out of range");

    const char **items = lua_newuserdatauv(L, (size_t)count * sizeof(*items), 0);
    for (lua_Unsigned i = 0; i < count; ++i) {
        luaL_argcheck(L, lua_rawgeti(L, 2, (lua_Integer)i + 1) == LUA_TSTRING, 2, "expected string select items");
        items[i] = c_string(L, -1);
        lua_pop(L, 1);
    }
    window->setting_control = true;
    const bool changed = xui_lua_host_set_select_items(window->host, widget.id, items, (size_t)count, (int)selected);
    window->setting_control = false;
    if (!changed) return fail(L, "Could not replace the select items");
    discard_select_changes(window, widget.id);
    lua_pushboolean(L, true);
    return 1;
}

static int step(lua_State *L)
{
    lua_window *window = get_window(L);
    const lua_Integer timeout_ms = luaL_optinteger(L, 2, 0);
    luaL_argcheck(L, timeout_ms >= 0 && timeout_ms <= INT_MAX, 2, "invalid timeout");
    char error[160];
    if (window->queue_failed) return fail(L, "Could not enqueue the xui event");
    /* Return to Lua immediately when there are already events to consume. */
    const int wait_ms = window->first ? 0 : (int)timeout_ms;
    if (window->host && !xui_lua_host_step(window->host, wait_ms, error, sizeof(error))) return fail(L, error);
    if (window->host && !window->close_reported) {
        xui_rect viewport;
        if (xui_get_bounds(window->ui, XUI_ROOT, &viewport) && viewport.width > 0 && viewport.height > 0 &&
            (viewport.width != window->viewport.width || viewport.height != window->viewport.height)) {
            queue_event(window, EVENT_RESIZE, NULL, viewport);
            window->viewport = viewport;
        }
        if (xui_lua_host_closed(window->host)) {
            queue_event(window, EVENT_CLOSE, NULL, (xui_rect){0});
            window->close_reported = true;
        }
    }
    if (window->queue_failed) return fail(L, "Could not enqueue the xui event");
    lua_pushboolean(L, true);
    return 1;
}

static void push_widget_event(lua_State *L, const xui_layout_event *data)
{
    static const char *const types[] = {
        [XUI_ACTION_CLICK] = "click", [XUI_ACTION_SELECT] = "select",
        [XUI_ACTION_CHANGE] = "change", [XUI_ACTION_SUBMIT] = "submit",
    };
    lua_pushstring(L, types[data->type]);
    lua_setfield(L, -2, "type");
    lua_pushinteger(L, (lua_Integer)data->widget);
    lua_setfield(L, -2, "widget");
    if (data->id) {
        lua_pushstring(L, data->id);
        lua_setfield(L, -2, "id");
    }
    if (data->name) {
        lua_pushstring(L, data->name);
        lua_setfield(L, -2, "action");
    }
    if (data->text) {
        lua_pushstring(L, data->text);
        lua_setfield(L, -2, "text");
    }
    if (data->value_type != XUI_LAYOUT_CONTROL_NONE) {
        if (data->value_type == XUI_LAYOUT_CONTROL_CHECKBOX) lua_pushboolean(L, data->value);
        else lua_pushinteger(L, data->value);
        lua_setfield(L, -2, "value");
    }
    if (data->type == XUI_ACTION_SELECT) {
        lua_pushstring(L, data->node_id);
        lua_setfield(L, -2, "node_id");
        lua_pushstring(L, data->node_label);
        lua_setfield(L, -2, "node_label");
    }
}

static int set_shortcut(lua_State *L)
{
    static const char *const keys[] = {
        "tab", "enter", "escape", "space", "backspace", "delete",
        "left", "right", "up", "down", "home", "end", "page_up", "page_down", "insert",
        NULL
    };
    static const char *const names[] = {"shift", "control", "alt", "super", "primary", NULL};
    const unsigned flags[] = {XUI_MOD_SHIFT, XUI_MOD_CONTROL, XUI_MOD_ALT, XUI_MOD_SUPER,
#ifdef _WIN32
        XUI_MOD_CONTROL
#else
        XUI_MOD_SUPER
#endif
    };
    lua_window *window = get_window(L);
    const char *name = c_string(L, 2);
    const size_t length = strlen(name);
    xui_key key;
    if (length == 1 && ((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= '0' && name[0] <= '9'))) {
        key = (xui_key)name[0];
    } else if (length == 2 && name[0] == 'F' && name[1] >= '1' && name[1] <= '9') {
        key = (xui_key)(XUI_KEY_F1 + name[1] - '1');
    } else if (length == 3 && name[0] == 'F' && name[1] == '1' && name[2] >= '0' && name[2] <= '2') {
        key = (xui_key)(XUI_KEY_F10 + name[2] - '0');
    } else {
        key = (xui_key)(XUI_KEY_TAB + luaL_checkoption(L, 2, NULL, keys));
    }
    luaL_checktype(L, 3, LUA_TTABLE);
    unsigned modifiers = 0;
    const lua_Unsigned count = lua_rawlen(L, 3);
    luaL_argcheck(L, count <= 4, 3, "expected up to four modifiers");
    for (lua_Unsigned i = 1; i <= count; ++i) {
        lua_rawgeti(L, 3, (lua_Integer)i);
        c_string(L, -1);
        const unsigned flag = flags[luaL_checkoption(L, -1, NULL, names)];
        luaL_argcheck(L, !(modifiers & flag), 3, "duplicate modifier");
        modifiers |= flag;
        lua_pop(L, 1);
    }
    const char *action = lua_isnoneornil(L, 4) ? NULL : c_string(L, 4);
    luaL_argcheck(L, !action || *action, 4, "empty action");
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    xui_widget_id edit = XUI_INVALID_WIDGET;
    if (!lua_isnoneornil(L, 5)) {
        edit = xui_layout_find_slot(window->layout, c_string(L, 5));
        if (edit == XUI_INVALID_WIDGET) return fail(L, "Unknown edit slot");
    }
    lua_shortcut **entry = &window->shortcuts;
    while (*entry && ((*entry)->key != key || (*entry)->modifiers != modifiers || (*entry)->edit != edit))
        entry = &(*entry)->next;
    lua_shortcut *prior = *entry;
    lua_shortcut *next = prior ? prior->next : NULL;
    if (action) {
        const size_t size = strlen(action) + 1;
        lua_shortcut *item = malloc(sizeof(*item) + size);
        if (!item) return fail(L, "Could not allocate shortcut");
        *item = (lua_shortcut){next, key, modifiers, edit};
        memcpy(item->action, action, size);
        *entry = item;
    } else {
        *entry = next;
    }
    free(prior);
    lua_pushboolean(L, true);
    return 1;
}

static int poll_event(lua_State *L)
{
    lua_window *window = get_window(L);
    queued_event *event = window->first;
    if (!event) return 0;
    lua_createtable(L, 0, event->kind == EVENT_WIDGET ? 6 : 3);
    switch (event->kind) {
    case EVENT_WIDGET:
        push_widget_event(L, &event->data);
        break;
    case EVENT_RESIZE:
        lua_pushliteral(L, "resize");
        lua_setfield(L, -2, "type");
        lua_pushnumber(L, event->viewport.width);
        lua_setfield(L, -2, "width");
        lua_pushnumber(L, event->viewport.height);
        lua_setfield(L, -2, "height");
        break;
    case EVENT_CLOSE:
        lua_pushliteral(L, "close");
        lua_setfield(L, -2, "type");
        break;
    case EVENT_SHORTCUT:
        lua_pushliteral(L, "shortcut");
        lua_setfield(L, -2, "type");
        lua_pushstring(L, event->data.name);
        lua_setfield(L, -2, "action");
        if (event->data.id) {
            lua_pushstring(L, event->data.id);
            lua_setfield(L, -2, "id");
        }
        break;
    case EVENT_CONTEXT_MENU:
        lua_pushliteral(L, "context_menu");
        lua_setfield(L, -2, "type");
        lua_pushnumber(L, event->viewport.x);
        lua_setfield(L, -2, "x");
        lua_pushnumber(L, event->viewport.y);
        lua_setfield(L, -2, "y");
        break;
    }
    window->first = event->next;
    if (!window->first) window->last = NULL;
    --window->count;
    free(event);
    return 1;
}

static bool menu_option(lua_State *L, int index, const char *key, bool fallback)
{
    raw_field(L, index, key);
    luaL_argcheck(L, lua_isnil(L, -1) || lua_isboolean(L, -1), 2, key);
    const bool result = lua_isnil(L, -1) ? fallback : lua_toboolean(L, -1);
    lua_pop(L, 1);
    return result;
}

static int popup_menu(lua_State *L)
{
    lua_window *window = get_window(L);
    luaL_checktype(L, 2, LUA_TTABLE);
    const lua_Unsigned count = lua_rawlen(L, 2);
    luaL_argcheck(L, count > 0 && count <= 256, 2, "expected 1 to 256 menu items");
    const lua_Number x = luaL_checknumber(L, 3), y = luaL_checknumber(L, 4);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    xui_rect viewport;
    if (!xui_get_bounds(window->ui, XUI_ROOT, &viewport)) return fail(L, "The window has no bounds");
    luaL_argcheck(L, x >= 0 && x <= viewport.width, 3, "outside window");
    luaL_argcheck(L, y >= 0 && y <= viewport.height, 4, "outside window");

    xui_lua_popup_item *items = lua_newuserdatauv(L, (size_t)count * sizeof(*items), 0);
    for (lua_Unsigned i = 0; i < count; ++i) {
        const int kind = lua_rawgeti(L, 2, (lua_Integer)i + 1);
        xui_lua_popup_item item = {0};
        if (kind == LUA_TTABLE) {
            const int index = lua_gettop(L);
            raw_field(L, index, "label");
            luaL_argcheck(L, lua_type(L, -1) == LUA_TSTRING, 2, "expected a menu item label");
            item.label = c_string(L, -1);
            lua_pop(L, 1);
            item.enabled = menu_option(L, index, "enabled", true);
            item.checked = menu_option(L, index, "checked", false);
        } else if (kind == LUA_TSTRING) {
            item.label = c_string(L, -1);
            item.enabled = true;
        } else {
            luaL_argcheck(L, kind == LUA_TBOOLEAN && !lua_toboolean(L, -1), 2,
                "expected a label, an item table, or false for a separator");
        }
        luaL_argcheck(L, !item.label || *item.label, 2, "expected a nonempty menu label");
        items[i] = item;
        lua_pop(L, 1);
    }
    size_t selected = 0;
    const xui_lua_host_result result = xui_lua_host_popup_menu(window->host,
        (xui_point){(float)x, (float)y}, items, (size_t)count, &selected);
    if (result == XUI_HOST_ERROR) return fail(L, "Could not show the native menu");
    if (result == XUI_HOST_OK) lua_pushinteger(L, (lua_Integer)selected);
    else lua_pushnil(L);
    return 1;
}

static int should_close(lua_State *L)
{
    lua_pushboolean(L, xui_lua_host_closed(get_window(L)->host));
    return 1;
}

static int window_size(lua_State *L)
{
    lua_window *window = get_window(L);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    xui_rect viewport = window->viewport;
    xui_get_bounds(window->ui, XUI_ROOT, &viewport);
    if (viewport.width <= 0 || viewport.height <= 0) viewport = window->viewport;
    lua_pushnumber(L, viewport.width);
    lua_pushnumber(L, viewport.height);
    return 2;
}

static const char *dialog_option(lua_State *L, const char *key)
{
    lua_pushstring(L, key);
    lua_rawget(L, 2);
    if (lua_isnil(L, -1)) return NULL;
    if (lua_type(L, -1) != LUA_TSTRING) luaL_error(L, "file dialog option '%s' must be a string", key);
    return c_string(L, -1);
}

static int window_path_dialog(lua_State *L, xui_lua_dialog_kind kind)
{
    lua_window *window = get_window(L);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    xui_lua_dialog_options options = {0};
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        options.title = dialog_option(L, "title");
        options.directory = dialog_option(L, "directory");
        if (kind == XUI_DIALOG_SAVE) options.name = dialog_option(L, "name");
    }
    char *path;
    char error[160];
    const xui_lua_host_result result = xui_lua_host_pick_path(window->host, kind, &options, &path, error, sizeof(error));
    if (result == XUI_HOST_ERROR) return fail(L, error);
    if (result == XUI_HOST_NO_RESULT) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L, path);
    free(path);
    return 1;
}

static int window_open_file(lua_State *L) { return window_path_dialog(L, XUI_DIALOG_OPEN); }
static int window_save_file(lua_State *L) { return window_path_dialog(L, XUI_DIALOG_SAVE); }
static int window_select_folder(lua_State *L) { return window_path_dialog(L, XUI_DIALOG_FOLDER); }

static int window_get_clipboard(lua_State *L)
{
    lua_window *window = get_window(L);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    char *text;
    const xui_lua_host_result result = xui_lua_host_read_clipboard(window->host, &text);
    if (result == XUI_HOST_ERROR) return fail(L, "Could not read xui clipboard text");
    if (result == XUI_HOST_NO_RESULT) {
        lua_pushnil(L);
        return 1;
    }
    char *out = text;
    for (const char *in = text; *in; ++in) {
        if (*in != '\r' || in[1] != '\n') *out++ = *in;
    }
    *out = '\0';
    lua_pushstring(L, text);
    free(text);
    return 1;
}

static int window_set_clipboard(lua_State *L)
{
    lua_window *window = get_window(L);
    luaL_checktype(L, 2, LUA_TSTRING);
    const char *text = c_string(L, 2);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    if (!xui_lua_host_write_clipboard(window->host, text)) return fail(L, "Could not write xui clipboard text");
    lua_pushboolean(L, true);
    return 1;
}

typedef struct {
    const char *name;
    size_t offset;
    bool color;
} theme_field;

#define THEME_COLOR(type, member) {#member, offsetof(type, member), true}
#define THEME_NUMBER(type, member) {#member, offsetof(type, member), false}
static const theme_field button_fields[] = {
    THEME_COLOR(xui_button_style, normal), THEME_COLOR(xui_button_style, hover),
    THEME_COLOR(xui_button_style, pressed), THEME_COLOR(xui_button_style, text),
    THEME_NUMBER(xui_button_style, text_size),
    {NULL, 0, false},
};
static const theme_field tree_fields[] = {
    THEME_COLOR(xui_tree_style, background), THEME_COLOR(xui_tree_style, hover),
    THEME_COLOR(xui_tree_style, selected), THEME_COLOR(xui_tree_style, text),
    THEME_COLOR(xui_tree_style, indicator), THEME_NUMBER(xui_tree_style, row_height),
    THEME_NUMBER(xui_tree_style, indent), THEME_NUMBER(xui_tree_style, text_size),
    {NULL, 0, false},
};
#undef THEME_COLOR
#undef THEME_NUMBER

static const struct {
    const char *name;
    size_t offset;
    const theme_field *fields;
} theme_groups[] = {
    {"button", offsetof(xui_theme, button), button_fields},
    {"tree", offsetof(xui_theme, tree), tree_fields},
};

static bool theme_key(lua_State *L, int index, const char *name)
{
    if (lua_type(L, index) != LUA_TSTRING) return false;
    size_t length;
    const char *key = lua_tolstring(L, index, &length);
    return strlen(name) == length && memcmp(key, name, length) == 0;
}

static bool read_theme_color(lua_State *L, xui_color *color)
{
    if (lua_type(L, -1) != LUA_TSTRING) return false;
    size_t length;
    const char *text = lua_tolstring(L, -1, &length);
    uint32_t rgba;
    if ((length != 7 && length != 9) || text[0] != '#' || !xui_parse_hex(text + 1, length - 1, &rgba))
        return false;
    if (length == 7) rgba = (rgba << 8) | 255u;
    *color = (xui_color){(uint8_t)(rgba >> 24), (uint8_t)(rgba >> 16), (uint8_t)(rgba >> 8), (uint8_t)rgba};
    return true;
}

static int patch_theme_group(lua_State *L, const char *name, const theme_field *fields, unsigned char *style)
{
    if (!lua_istable(L, -1)) return luaL_error(L, "theme.%s must be a table", name);
    const int index = lua_gettop(L);
    lua_pushnil(L);
    while (lua_next(L, index)) {
        const theme_field *field = fields;
        while (field->name && !theme_key(L, -2, field->name)) ++field;
        if (!field->name) return luaL_error(L, "unknown field in theme.%s", name);
        if (field->color) {
            if (!read_theme_color(L, (xui_color *)(style + field->offset)))
                return luaL_error(L, "theme.%s.%s must be #RRGGBB or #RRGGBBAA", name, field->name);
        } else {
            const lua_Number number = lua_tonumber(L, -1);
            if (lua_type(L, -1) != LUA_TNUMBER || !isfinite(number) || number < 0 || number > FLT_MAX)
                return luaL_error(L, "theme.%s.%s must be a finite nonnegative number", name, field->name);
            *(float *)(style + field->offset) = (float)number;
        }
        lua_pop(L, 1);
    }
    return 0;
}

static int window_get_theme(lua_State *L)
{
    lua_window *window = get_window(L);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    const xui_theme theme = xui_get_theme(window->ui);
    lua_createtable(L, 0, 2);
    for (size_t i = 0; i < sizeof(theme_groups) / sizeof(theme_groups[0]); ++i) {
        const unsigned char *style = (const unsigned char *)&theme + theme_groups[i].offset;
        lua_newtable(L);
        for (const theme_field *field = theme_groups[i].fields; field->name; ++field) {
            if (field->color) {
                const xui_color color = *(const xui_color *)(style + field->offset);
                char hex[10];
                snprintf(hex, sizeof(hex), "#%02X%02X%02X%02X",
                    (unsigned)color.r, (unsigned)color.g, (unsigned)color.b, (unsigned)color.a);
                lua_pushstring(L, hex);
            } else {
                lua_pushnumber(L, *(const float *)(style + field->offset));
            }
            lua_setfield(L, -2, field->name);
        }
        lua_setfield(L, -2, theme_groups[i].name);
    }
    return 1;
}

static int window_set_theme(lua_State *L)
{
    lua_window *window = get_window(L);
    if (xui_lua_host_closed(window->host)) return fail(L, "The xui window is closed");
    xui_theme theme = xui_get_theme(window->ui);
    const bool reset = lua_isnoneornil(L, 2);
    if (!reset) {
        luaL_checktype(L, 2, LUA_TTABLE);
        lua_pushnil(L);
        while (lua_next(L, 2)) {
            size_t i = 0;
            const size_t count = sizeof(theme_groups) / sizeof(theme_groups[0]);
            while (i < count && !theme_key(L, -2, theme_groups[i].name)) ++i;
            if (i == count) return luaL_error(L, "unknown theme group");
            patch_theme_group(L, theme_groups[i].name, theme_groups[i].fields,
                (unsigned char *)&theme + theme_groups[i].offset);
            lua_pop(L, 1);
        }
    }
    if (!xui_set_theme(window->ui, reset ? NULL : &theme))
        return luaL_argerror(L, 2, "theme text sizes must be positive and tree row_height must be at least 1");
    xui_lua_host_redraw(window->host);
    lua_pushboolean(L, true);
    return 1;
}

static int close_window(lua_State *L)
{
    cleanup(get_window(L));
    return 0;
}

#ifdef _WIN32
__declspec(dllexport)
#endif
int luaopen_xui(lua_State *L)
{
    static const luaL_Reg methods[] = {
        {"step", step}, {"should_close", should_close}, {"close", close_window}, {"size", window_size},
        {"load_layout", load_layout}, {"find", find_widget}, {"set_text", set_text}, {"poll_event", poll_event},
        {"set_tree_nodes", set_tree_nodes}, {"attach_edit", attach_edit}, {"get_edit_text", get_edit_text},
        {"set_edit_text", set_edit_text}, {"set_shortcut", set_shortcut},
        {"attach_splitter", attach_splitter}, {"set_splitter_position", set_splitter_position},
        {"popup_menu", popup_menu},
        {"get_theme", window_get_theme}, {"set_theme", window_set_theme},
        {"open_file", window_open_file}, {"save_file", window_save_file}, {"select_folder", window_select_folder},
        {"get_clipboard", window_get_clipboard}, {"set_clipboard", window_set_clipboard},
        {NULL, NULL},
    };
    static const luaL_Reg widget_methods[] = {
        {"bounds", widget_bounds}, {"set_visible", widget_set_visible}, {"focus", widget_focus},
        {"has_focus", widget_has_focus},
        {"set_enabled", widget_set_enabled}, {"is_enabled", widget_is_enabled},
        {"set_focus_enabled", widget_set_focus_enabled},
        {"get_text", widget_get_text}, {"set_text", widget_set_text}, {"attach_edit", widget_attach_edit},
        {"get_edit_selection", widget_get_edit_selection}, {"set_edit_selection", widget_set_edit_selection},
        {"replace_selection", widget_replace_selection},
        {"get_value", widget_get_value}, {"set_value", widget_set_value}, {"set_items", widget_set_items},
        {"set_nodes", widget_set_nodes}, {"refresh_nodes", widget_refresh_nodes},
        {"set_rich_nodes", widget_set_rich_nodes}, {"scroll_position", widget_scroll_position},
        {"scroll_to", widget_scroll_to}, {"get_selected_text", widget_get_selected_text},
        {"get_selection", widget_get_selection}, {"set_selection", widget_set_selection}, {NULL, NULL},
    };
    static const luaL_Reg module[] = {{"open", open_window}, {NULL, NULL}};
    if (luaL_newmetatable(L, window_type)) {
        lua_pushcfunction(L, close_window);
        lua_setfield(L, -2, "__gc");
        lua_pushcfunction(L, close_window);
        lua_setfield(L, -2, "__close");
        luaL_newlib(L, methods);
        lua_setfield(L, -2, "__index");
    }
    lua_pop(L, 1);
    if (luaL_newmetatable(L, widget_type)) {
        luaL_newlib(L, widget_methods);
        lua_setfield(L, -2, "__index");
    }
    lua_pop(L, 1);
    luaL_newlib(L, module);
    return 1;
}
