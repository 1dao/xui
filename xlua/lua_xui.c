#if defined(XUI_USE_SYSTEM_LUA)
#include "lua.h"
#include "lauxlib.h"
#else
#if defined(_WIN32) && !defined(XUI_LUA_STATIC)
#define LUA_BUILD_AS_DLL
#endif
#include "minilua.h"
#endif

#include "lua_xui.h"
#include "lua_xui_markdown.h"
#include "json.h"
#include "utils.h"
#include "image.h"

#include <float.h>
#include <limits.h>
#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include "win32.h"
#endif

static const char window_type[] = "xui.window";
static const char widget_type[] = "xui.widget";

#if defined(_WIN32) || defined(__APPLE__)
#ifdef __APPLE__
static const char texture_type[] = "xui.metal.texture";
#else
static const char texture_type[] = "xui.win32.texture";
#endif

typedef struct {
    xui_window *window;
    xui_window **owner;
    xui_texture handle;
    xui_rect source;
} lua_texture;

static int destroy_texture(lua_State *L)
{
    lua_texture *texture = luaL_checkudata(L, 1, texture_type);
    xui_window_destroy_texture(texture->handle);
    texture->handle = NULL;
    return 0;
}

static bool push_texture(lua_State *L, xui_window *window, const void *rgba, size_t length,
    uint32_t width, uint32_t height, uint32_t pitch)
{
    if (xui_window_closed(window)) return false;
    lua_texture *texture = lua_newuserdatauv(L, sizeof(*texture), 1);
    *texture = (lua_texture){.window = window, .source = {0, 0, (float)width, (float)height}};
    luaL_setmetatable(L, texture_type);
    texture->handle = xui_window_create_texture(window, rgba, length, width, height, pitch);
    if (!texture->handle) lua_pop(L, 1);
    return texture->handle != NULL;
}

static void retain_texture_owner(lua_State *L, int owner)
{
    lua_texture *texture = lua_touserdata(L, -1);
    texture->owner = luaL_checkudata(L, owner, window_type);
    lua_pushvalue(L, owner);
    lua_setiuservalue(L, -2, 1);
}

static bool valid_texture(const lua_texture *texture, const xui_window *window)
{
    return texture->window == window && texture->handle && (!texture->owner || *texture->owner == window);
}
#endif

typedef struct {
    xui_widget_id id;
    bool slot;
} lua_widget;

static int fail(lua_State *L, const char *message)
{
    lua_pushnil(L);
    lua_pushstring(L, message);
    return 2;
}

static const char *c_string(lua_State *L, int index)
{
    size_t length;
    const char *text = luaL_checklstring(L, index, &length);
    luaL_argcheck(L, !memchr(text, '\0', length), index, "embedded NUL");
    return text;
}

#include "lua_xui_json.inl"

static xui_window **window_handle(lua_State *L) { return luaL_checkudata(L, 1, window_type); }
static xui_window *get_window(lua_State *L) { return *window_handle(L); }

#if defined(_WIN32) || defined(__APPLE__)
static bool push_owned_texture(lua_State *L, int owner, const void *rgba, size_t length,
    uint32_t width, uint32_t height, uint32_t pitch)
{
    owner = lua_absindex(L, owner);
    xui_window *window = *(xui_window **)luaL_checkudata(L, owner, window_type);
    if (!push_texture(L, window, rgba, length, width, height, pitch)) return false;
    retain_texture_owner(L, owner);
    return true;
}

#ifdef __APPLE__
bool xui_lua_push_metal_texture(lua_State *L, int owner, const void *rgba, size_t length,
    uint32_t width, uint32_t height, uint32_t pitch)
{
    return push_owned_texture(L, owner, rgba, length, width, height, pitch);
}
#else
bool xui_lua_push_win32_texture(lua_State *L, xui_window *window, const void *rgba, size_t length,
    uint32_t width, uint32_t height, uint32_t pitch)
{
    return push_texture(L, window, rgba, length, width, height, pitch);
}
#endif

#include "lua_xui_images.inl"

static int window_create_texture(lua_State *L)
{
    size_t length;
    const char *pixels = luaL_checklstring(L, 2, &length);
    const lua_Integer width = luaL_checkinteger(L, 3);
    const lua_Integer height = luaL_checkinteger(L, 4);
    luaL_argcheck(L, width > 0 && width <= 16384, 3, "invalid texture width");
    luaL_argcheck(L, height > 0 && height <= 16384, 4, "invalid texture height");
    const lua_Integer pitch = luaL_optinteger(L, 5, width * 4);
    luaL_argcheck(L, pitch >= width * 4 && (lua_Unsigned)pitch <= UINT32_MAX, 5, "invalid texture pitch");
    luaL_argcheck(L, xui_valid_rgba8(pixels, length, (uint32_t)width, (uint32_t)height, (size_t)pitch),
        2, "incomplete RGBA pixels");
    if (!push_owned_texture(L, 1, pixels, length, (uint32_t)width,
            (uint32_t)height, (uint32_t)pitch)) return fail(L, "Could not upload the texture");
    return 1;
}

static int window_image_texture(lua_State *L)
{
    return _xui_lua_image_texture(L, 1, 2);
}

static int window_enable_image_paste(lua_State *L)
{
    xui_window *window = get_window(L);
    const xui_widget_id target = xui_window_find(window, c_string(L, 2));
    lua_Integer capacity = luaL_optinteger(L, 3, 4);
    luaL_argcheck(L, capacity >= 1 && capacity <= 64, 3, "expected a capacity from 1 to 64");
    if (!xui_window_enable_image_paste_with_capacity(window, target, (unsigned)capacity))
        return fail(L, "Expected an attached multiline edit control");
    lua_pushboolean(L, true);
    return 1;
}

static int window_take_image_paste(lua_State *L)
{
    xui_window *window = get_window(L);
    return _xui_lua_take_image_paste(L, window, xui_window_find(window, c_string(L, 2)));
}
#endif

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

xui_window **xui_lua_window_handle(lua_State *L)
{
    xui_window **handle = lua_newuserdatauv(L, sizeof(*handle), 2);
    *handle = NULL;
    luaL_setmetatable(L, window_type);
    lua_newtable(L);
    lua_setiuservalue(L, -2, 2);
    return handle;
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
    xui_window **handle = xui_lua_window_handle(L);
    *handle = xui_window_open((int)width, (int)height, title);
    if (!*handle) return fail(L, "Could not initialize the xui window and renderer");
    return 1;
}

static int load_layout(lua_State *L)
{
    xui_window *window = get_window(L);
    size_t length;
    const char *json = luaL_checklstring(L, 2, &length);
    char error[168];
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!xui_window_load_layout(window, json, length, error, sizeof(error))) return fail(L, error);
    lua_pushboolean(L, true);
    return 1;
}

static int load_layout_file(lua_State *L)
{
    xui_window *window = get_window(L);
    const char *path = c_string(L, 2);
    char error[168];
#ifdef _WIN32
    wchar_t *wide = xui_utf8_to_utf16_alloc(path, strlen(path));
    if (!wide) return fail(L, "Could not convert layout path to UTF-16");
    const bool loaded = xui_window_load_layout_file(window, wide, error, sizeof(error));
    free(wide);
#else
    const bool loaded = xui_window_load_layout_file(window, path, error, sizeof(error));
#endif
    if (!loaded) return fail(L, error);
    lua_pushboolean(L, true);
    return 1;
}

static int set_text(lua_State *L)
{
    xui_window *window = get_window(L);
    const char *id = c_string(L, 2);
    const char *text = c_string(L, 3);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    lua_pushboolean(L, xui_window_set_text(window, xui_window_find(window, id), text));
    return 1;
}

static int find_widget(lua_State *L)
{
    xui_window *window = get_window(L);
    const char *name = c_string(L, 2);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    const xui_widget_id id = xui_window_find(window, name);
    if (id == XUI_INVALID_WIDGET) return 0;
    lua_widget *widget = lua_newuserdatauv(L, sizeof(*widget), 1);
    *widget = (lua_widget){id, xui_window_find_slot(window, name) == id};
    luaL_setmetatable(L, widget_type);
    lua_pushvalue(L, 1);
    lua_setiuservalue(L, -2, 1);
    return 1;
}

static xui_window *widget_window(lua_State *L, lua_widget *widget)
{
    const lua_widget *handle = luaL_checkudata(L, 1, widget_type);
    *widget = *handle;
    lua_getiuservalue(L, 1, 1);
    xui_window **handle_ptr = luaL_checkudata(L, -1, window_type);
    lua_pop(L, 1);
    return *handle_ptr;
}

#if defined(_WIN32) || defined(__APPLE__)
static int push_texture_refs(lua_State *L)
{
    if (luaL_testudata(L, 1, widget_type)) lua_getiuservalue(L, 1, 1);
    else lua_pushvalue(L, 1);
    lua_getiuservalue(L, -1, 2);
    lua_remove(L, -2);
    return lua_gettop(L);
}
#endif

static int widget_bounds(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    xui_rect rect;
    if (!xui_window_bounds(window, widget.id, &rect)) return fail(L, "The widget has no bounds");
    lua_pushnumber(L, rect.x);
    lua_pushnumber(L, rect.y);
    lua_pushnumber(L, rect.width);
    lua_pushnumber(L, rect.height);
    return 4;
}

static int widget_node_bounds(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    const char *node = c_string(L, 2);
    xui_rect rect;
    if (!xui_window_tree_node_bounds(window, widget.id, node, &rect)) return 0;
    lua_pushnumber(L, rect.x);
    lua_pushnumber(L, rect.y);
    lua_pushnumber(L, rect.width);
    lua_pushnumber(L, rect.height);
    return 4;
}

static int widget_set_visible(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    luaL_checktype(L, 2, LUA_TBOOLEAN);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!xui_window_set_visible(window, widget.id, lua_toboolean(L, 2))) return fail(L, "Could not change widget visibility");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_focus(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!xui_window_focus(window, widget.id))
        return fail(L, widget.slot ? "The native edit cannot receive focus" : "The widget cannot receive UI focus");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_set_bounds(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    const lua_Number x = luaL_checknumber(L, 2), y = luaL_checknumber(L, 3);
    const lua_Number width = luaL_checknumber(L, 4), height = luaL_checknumber(L, 5);
    if (!isfinite(x) || !isfinite(y) || !isfinite(width) || !isfinite(height) ||
        fabs(x) > FLT_MAX || fabs(y) > FLT_MAX || width < 0 || width > FLT_MAX || height < 0 || height > FLT_MAX)
        return fail(L, "Invalid widget bounds");
    if (!xui_window_set_bounds(window, widget.id, (xui_rect){(float)x, (float)y, (float)width, (float)height}))
        return fail(L, "Could not set widget bounds");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_set_layout_insets(lua_State *L)
{
    luaL_checktype(L, 2, LUA_TTABLE);
    const char *const sides[] = {"left", "top", "right", "bottom"};
    float offsets[4] = {0};
    lua_pushnil(L);
    while (lua_next(L, 2)) {
        const char *name = lua_type(L, -2) == LUA_TSTRING ? c_string(L, -2) : NULL;
        size_t side = 0;
        while (name && side < 4 && strcmp(sides[side], name) != 0) ++side;
        luaL_argcheck(L, name && side < 4, 2, "unknown layout inset");
        const lua_Number offset = luaL_checknumber(L, -1);
        luaL_argcheck(L, isfinite(offset) && offset >= 0 && offset <= 1000000, 2, "invalid layout inset");
        offsets[side] = (float)offset;
        lua_pop(L, 1);
    }
    const xui_insets insets = {offsets[0], offsets[1], offsets[2], offsets[3]};
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (!xui_window_set_layout_insets(window, widget.id, insets))
        return fail(L, "Insets require matching layout anchors");
    lua_pushboolean(L, true);
    return 1;
}

#if defined(_WIN32) || defined(__APPLE__)
static int widget_image_bounds(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    xui_rect box;
    if (!xui_window_image_bounds(window, widget.id, &box)) return fail(L, "Expected image");
    lua_pushnumber(L, box.x);
    lua_pushnumber(L, box.y);
    lua_pushnumber(L, box.width);
    lua_pushnumber(L, box.height);
    return 4;
}

static int widget_set_image_fit(lua_State *L)
{
    static const char *const modes[] = {"stretch", "contain", "cover", NULL};
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    xui_image_fit fit = (xui_image_fit)luaL_checkoption(L, 2, "stretch", modes);
    lua_pushboolean(L, xui_window_set_image_fit(window, widget.id, fit, lua_toboolean(L, 3)));
    return 1;
}

static int widget_set_image(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    const lua_texture *texture = lua_isnoneornil(L, 2) ? NULL : luaL_checkudata(L, 2, texture_type);
    luaL_argcheck(L, !texture || valid_texture(texture, window), 2, "invalid texture for window");
    if (!xui_window_set_image(window, widget.id, texture ? texture->handle : NULL,
        texture ? texture->source : (xui_rect){0})) return fail(L, "Could not set widget image");
    const int refs = push_texture_refs(L);
    if (texture) lua_pushvalue(L, 2);
    else lua_pushnil(L);
    lua_rawseti(L, refs, (lua_Integer)widget.id);
    lua_pushboolean(L, true);
    return 1;
}
#endif

static int widget_has_focus(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    lua_pushboolean(L, xui_window_has_focus(window, widget.id));
    return 1;
}

static int widget_set_focus_enabled(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    luaL_checktype(L, 2, LUA_TBOOLEAN);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!xui_window_set_focus_enabled(window, widget.id, lua_toboolean(L, 2)))
        return fail(L, "Could not change widget focus behavior");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_set_enabled(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    luaL_checktype(L, 2, LUA_TBOOLEAN);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!xui_window_set_enabled(window, widget.id, lua_toboolean(L, 2))) return fail(L, "Could not change widget enabled state");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_is_enabled(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    lua_pushboolean(L, xui_window_is_enabled(window, widget.id));
    return 1;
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
    xui_window *window = get_window(L);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    const xui_widget_id divider = xui_window_find(window, c_string(L, 2));
    const xui_widget_id first = xui_window_find(window, c_string(L, 3));
    const xui_widget_id second = xui_window_find(window, c_string(L, 4));
    xui_rect bounds;
    if (!xui_window_bounds(window, first, &bounds)) return fail(L, "Expected a layout panel");

    xui_window_splitter options = {.axis = XUI_SPLIT_X};
    if (!lua_isnoneornil(L, 5)) {
        luaL_checktype(L, 5, LUA_TTABLE);
        lua_getfield(L, 5, "axis");
        options.axis = luaL_checkoption(L, -1, "x", axes) ? XUI_SPLIT_Y : XUI_SPLIT_X;
        lua_pop(L, 1);
    }
    options.size = splitter_option(L, "size", 8);
    luaL_argcheck(L, options.size > 0, 5, "size must be positive");
    options.first_min = splitter_option(L, "first_min", 0);
    options.second_min = splitter_option(L, "second_min", 0);
    const float position = splitter_option(L, "position", options.axis == XUI_SPLIT_X ? bounds.width : bounds.height);
    if (!xui_window_attach_splitter(window, divider, first, second, &options, position))
        return fail(L, "Could not attach splitter to the layout panels");
    lua_pushboolean(L, true);
    return 1;
}

static int set_splitter_position(lua_State *L)
{
    xui_window *window = get_window(L);
    const char *name = c_string(L, 2);
    const float position = (float)luaL_checknumber(L, 3);
    luaL_argcheck(L, isfinite(position) && position >= 0, 3, "invalid splitter position");
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    const xui_widget_id divider = xui_window_find(window, name);
    if (!xui_window_set_splitter_position(window, divider, position)) return fail(L, "Unknown splitter");
    lua_pushboolean(L, true);
    return 1;
}

static int set_splitter_collapsed(lua_State *L)
{
    xui_window *window = get_window(L);
    const char *name = c_string(L, 2);
    luaL_checktype(L, 3, LUA_TBOOLEAN);
    const xui_widget_id divider = xui_window_find(window, name);
    if (!xui_window_set_splitter_collapsed(window, divider, lua_toboolean(L, 3)))
        return fail(L, "Unknown splitter");
    lua_pushboolean(L, true);
    return 1;
}

typedef enum {
    TREE_REPLACE, TREE_REFRESH, TREE_RICH_TOP, TREE_RICH_END, TREE_RICH_PRESERVE, TREE_RICH_FOLLOW, TREE_PATCH_CODE,
} tree_update;

static void raw_field(lua_State *L, int index, const char *key)
{
    index = lua_absindex(L, index);
    lua_pushstring(L, key);
    lua_rawget(L, index);
}

static bool read_theme_color(lua_State *L, xui_color *color);

static void read_rich_colors(lua_State *L, xui_text_style *style, int keep, int row, lua_Integer key, int arg)
{
    const char *const fields[] = {"foreground", "background", "caption", "table_border"};
    xui_color *const colors[] = {&style->foreground, &style->background, &style->caption, &style->table_border};
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        raw_field(L, row, fields[i]);
        if (!lua_isnil(L, -1))
            luaL_argcheck(L, read_theme_color(L, colors[i]), arg, "invalid rich text color");
        lua_pop(L, 1);
    }
    raw_field(L, row, "colors");
    if (!lua_isnil(L, -1)) {
        luaL_argcheck(L, lua_istable(L, -1), arg, "expected an array of color spans");
        const int spans = lua_gettop(L);
        const size_t count = lua_rawlen(L, spans);
        luaL_argcheck(L, count <= SIZE_MAX / sizeof(xui_text_color_span), arg, "too many color spans");
        if (count) {
            xui_text_color_span *values = lua_newuserdatauv(L, count * sizeof(*values), 0);
            lua_rawseti(L, keep, -key);
            for (size_t i = 0; i < count; ++i) {
                lua_rawgeti(L, spans, (lua_Integer)i + 1);
                luaL_argcheck(L, lua_istable(L, -1), arg, "expected a color span");
                lua_rawgeti(L, -1, 1);
                lua_rawgeti(L, -2, 2);
                lua_rawgeti(L, -3, 3);
                const lua_Integer start = luaL_checkinteger(L, -3);
                const lua_Integer end = luaL_checkinteger(L, -2);
                luaL_argcheck(L, start >= 0 && end > start && (uint64_t)end <= SIZE_MAX, arg, "invalid color span");
                values[i].range = (xui_text_span){(size_t)start, (size_t)end};
                luaL_argcheck(L, read_theme_color(L, &values[i].color), arg, "invalid span color");
                lua_pop(L, 4);
            }
            style->colors = values;
            style->color_count = count;
        }
    }
    lua_pop(L, 1);
}

static void read_rich_row(lua_State *L, xui_text_style *style, int keep, lua_Integer key, int arg,
    xui_window *window, int images, lua_Integer row_index)
{
    static const char *const kinds[] = {"paragraph", "heading", "list", "quote", "rule", "code", "copy_action", NULL};
    *style = (xui_text_style){0};
    const int row = lua_gettop(L);
#if defined(_WIN32) || defined(__APPLE__)
    raw_field(L, row, "image");
    if (!lua_isnil(L, -1)) {
        const lua_texture *texture = luaL_checkudata(L, -1, texture_type);
        luaL_argcheck(L, valid_texture(texture, window), arg, "invalid texture for window");
        style->image = texture->handle;
        style->image_source = texture->source;
        lua_pushvalue(L, -1);
        lua_rawseti(L, images, row_index);
    }
    lua_pop(L, 1);
#else
    (void)window;
    (void)images;
    (void)row_index;
#endif
    raw_field(L, row, "kind");
    style->kind = (xui_text_block_kind)luaL_checkoption(L, -1, "paragraph", kinds);
    lua_pop(L, 1);
    raw_field(L, row, "action_group");
    const lua_Integer action_group = luaL_optinteger(L, -1, 0);
    luaL_argcheck(L, action_group >= 0 && (uint64_t)action_group <= UINT_MAX, arg, "invalid action group");
    style->action_group = (unsigned)action_group;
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
    raw_field(L, row, "table_columns");
    const lua_Integer columns = luaL_optinteger(L, -1, 0);
    luaL_argcheck(L, columns >= 0 && columns <= 128, arg, "invalid table column count");
    style->table_columns = (unsigned)columns;
    lua_pop(L, 1);
    raw_field(L, row, "table_widths");
    if (!lua_isnil(L, -1)) {
        luaL_argcheck(L, columns >= 2 && lua_istable(L, -1) &&
            lua_rawlen(L, -1) == (size_t)columns - 1, arg, "expected widths for all but the last column");
        float *widths = lua_newuserdatauv(L, (size_t)(columns - 1) * sizeof(*widths), 0);
        /* Keep alive alongside bold and color spans until the tree copies the rows. */
        lua_rawseti(L, keep, key + 131072);
        for (lua_Integer i = 1; i < columns; ++i) {
            lua_rawgeti(L, -1, i);
            const lua_Integer width = luaL_checkinteger(L, -1);
            luaL_argcheck(L, width > 0 && width <= 65535, arg, "invalid table column width");
            widths[i - 1] = (float)width;
            lua_pop(L, 1);
        }
        style->table_widths = widths;
    }
    lua_pop(L, 1);
    read_rich_colors(L, style, keep, row, key, arg);
}

static int apply_tree_nodes(lua_State *L, xui_window *window, xui_widget_id widget, int index, tree_update update)
{
    luaL_checktype(L, index, LUA_TTABLE);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    const size_t count = lua_rawlen(L, index);
    luaL_argcheck(L, count <= 65536, index, "too many tree nodes");
    const bool rich = update >= TREE_RICH_TOP;
    xui_tree_node *nodes = count ? lua_newuserdatauv(L, count * sizeof(*nodes), 0) : NULL;
    xui_text_style *styles = rich && count ? lua_newuserdatauv(L, count * sizeof(*styles), 0) : NULL;
    // Keep the source nodes alive even if the caller supplied a weak table.
    lua_createtable(L, (int)count, 0);
    const int source = lua_gettop(L);
    int images = 0;
#if defined(_WIN32) || defined(__APPLE__)
    if (rich) {
        lua_newtable(L);
        images = lua_gettop(L);
    }
#endif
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
        if (rich) read_rich_row(L, &styles[i], source, (lua_Integer)(count + i + 1), index, window,
            images, (lua_Integer)i + 1);
        lua_pop(L, 1);
    }

    // Patches only accept code rows, so existing image references stay intact.
    if (update == TREE_PATCH_CODE) {
        if (!xui_window_patch_code_nodes(window, widget, nodes, count, styles))
            return fail(L, "Cannot patch these code nodes");
        lua_pushboolean(L, true);
        return 1;
    }
    const bool changed = rich
        ? xui_window_set_rich_nodes(window, widget, nodes, count, styles, (xui_window_scroll_mode)(update - TREE_RICH_TOP))
        : xui_window_set_nodes(window, widget, nodes, count, update == TREE_REFRESH);
    if (!changed) return fail(L, "Could not set xui tree nodes");
#if defined(_WIN32) || defined(__APPLE__)
    const int refs = push_texture_refs(L);
    if (images) lua_pushvalue(L, images);
    else lua_pushnil(L);
    lua_rawseti(L, refs, (lua_Integer)widget);
#endif
    lua_pushboolean(L, true);
    return 1;
}

static int set_tree_nodes(lua_State *L)
{
    xui_window *window = get_window(L);
    const char *id = c_string(L, 2);
    return apply_tree_nodes(L, window, xui_window_find(window, id), 3, TREE_REPLACE);
}

static int widget_set_nodes(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    return apply_tree_nodes(L, window, widget.id, 2, TREE_REPLACE);
}

static int widget_refresh_nodes(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    return apply_tree_nodes(L, window, widget.id, 2, TREE_REFRESH);
}

static int widget_patch_code_nodes(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    return apply_tree_nodes(L, window, widget.id, 2, TREE_PATCH_CODE);
}

static int widget_set_rich_nodes(lua_State *L)
{
    static const char *const modes[] = {"top", "end", "preserve", "follow", NULL};
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    const tree_update update = (tree_update)(TREE_RICH_TOP + luaL_checkoption(L, 3, "follow", modes));
    return apply_tree_nodes(L, window, widget.id, 2, update);
}

static int widget_scroll_position(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    float position, limit;
    if (!xui_window_get_scroll(window, widget.id, &position, &limit))
        return fail(L, "The widget has no scrollable viewport");
    lua_pushnumber(L, position);
    lua_pushnumber(L, limit);
    return 2;
}

static int widget_scroll_to(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    const lua_Number position = luaL_checknumber(L, 2);
    luaL_argcheck(L, isfinite(position) && position >= -FLT_MAX && position <= FLT_MAX, 2, "invalid scroll position");
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!xui_window_set_scroll(window, widget.id, (float)position)) return fail(L, "The widget has no scrollable viewport");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_get_selected_text(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    char *text;
    if (!xui_window_read_tree_selection(window, widget.id, &text)) return fail(L, "Could not read the tree text selection");
    lua_pushstring(L, text);
    xui_window_free_text(text);
    return 1;
}

static int widget_set_folder_icons(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    luaL_checktype(L, 2, LUA_TTABLE);
    const size_t count = lua_rawlen(L, 2);
    luaL_argcheck(L, count <= SIZE_MAX / sizeof(const char *), 2, "too many folder IDs");
    const char **ids = lua_newuserdatauv(L, count * sizeof(*ids), 0);
    for (size_t i = 0; i < count; ++i) {
        lua_rawgeti(L, 2, (lua_Integer)i + 1);
        luaL_argcheck(L, lua_type(L, -1) == LUA_TSTRING, 2, "expected folder IDs");
        ids[i] = c_string(L, -1);
        lua_pop(L, 1);
    }
    if (!xui_window_set_tree_folder_icons(window, widget.id, ids, count)) return fail(L, "Could not set folder icons");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_set_tree_copy_enabled(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    luaL_checktype(L, 2, LUA_TBOOLEAN);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!xui_window_set_tree_copy_enabled(window, widget.id, lua_toboolean(L, 2)))
        return fail(L, "The widget has no tree viewport");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_get_selection(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    const char *id, *label;
    if (!xui_window_get_tree_selection(window, widget.id, &id, &label)) return fail(L, "The widget is not a tree");
    if (!id) return 0;
    lua_pushstring(L, id);
    lua_pushstring(L, label);
    return 2;
}

static int widget_set_selection(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    const char *id = lua_isnoneornil(L, 2) ? NULL : c_string(L, 2);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!xui_window_set_tree_selection(window, widget.id, id)) return fail(L, "Could not select the xui tree node");
    lua_pushboolean(L, true);
    return 1;
}

static int attach_slot_edit(lua_State *L, xui_window *window, xui_widget_id slot, int text_index)
{
    static const char *const modes[] = {"single_line", "multiline", "read_only", NULL};
    static const char *const scrollbars[] = {"default", "auto", "hidden", NULL};
    const char *text = lua_isnoneornil(L, text_index) ? "" : c_string(L, text_index);
    const xui_edit_mode mode = (xui_edit_mode)luaL_checkoption(L, text_index + 1, "single_line", modes);
    luaL_argcheck(L, mode != XUI_EDIT_SINGLE_LINE || !strpbrk(text, "\r\n"), text_index, "expected single-line text");
    const int options_index = text_index + 2;
    xui_edit_options options = {0};
    if (!lua_isnoneornil(L, options_index)) {
        luaL_checktype(L, options_index, LUA_TTABLE);
        lua_getfield(L, options_index, "placeholder");
        if (!lua_isnil(L, -1)) {
            luaL_checktype(L, -1, LUA_TSTRING);
            options.placeholder = c_string(L, -1);
        }
        lua_getfield(L, options_index, "borderless");
        if (!lua_isnil(L, -1)) luaL_checktype(L, -1, LUA_TBOOLEAN);
        options.borderless = lua_toboolean(L, -1);
        lua_pop(L, 1);
        lua_getfield(L, options_index, "scrollbar");
        options.scrollbar = (xui_edit_scrollbar)luaL_checkoption(L, -1, "default", scrollbars);
    }
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (slot == XUI_INVALID_WIDGET || !xui_window_attach_edit_with_options(window, slot, text, mode, &options))
        return fail(L, "Could not attach an edit to the xui slot");
    lua_pushboolean(L, true);
    return 1;
}

static int attach_edit(lua_State *L)
{
    xui_window *window = get_window(L);
    const char *id = c_string(L, 2);
    return attach_slot_edit(L, window, xui_window_find_slot(window, id), 3);
}

static int widget_attach_edit(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    return attach_slot_edit(L, window, widget.slot ? widget.id : XUI_INVALID_WIDGET, 2);
}

static int read_slot_edit(lua_State *L, xui_window *window, xui_widget_id slot)
{
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    char *text = slot == XUI_INVALID_WIDGET ? NULL : xui_window_get_edit_text(window, slot);
    if (!text) return fail(L, "Could not read the xui slot edit");
    lua_pushstring(L, text);
    xui_window_free_text(text);
    return 1;
}

static int get_edit_text(lua_State *L)
{
    xui_window *window = get_window(L);
    const char *id = c_string(L, 2);
    return read_slot_edit(L, window, xui_window_find_slot(window, id));
}

static int write_slot_edit(lua_State *L, xui_window *window, xui_widget_id slot, const char *text)
{
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    const bool changed = slot != XUI_INVALID_WIDGET && xui_window_set_edit_text(window, slot, text);
    if (!changed)
        return fail(L, "Could not update the xui slot edit");
    lua_pushboolean(L, true);
    return 1;
}

static int set_edit_text(lua_State *L)
{
    xui_window *window = get_window(L);
    const char *id = c_string(L, 2);
    const char *text = c_string(L, 3);
    return write_slot_edit(L, window, xui_window_find_slot(window, id), text);
}

static int widget_get_text(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (widget.slot) return read_slot_edit(L, window, widget.id);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    const char *text = xui_window_get_text(window, widget.id);
    if (!text) return fail(L, "The widget does not have text");
    lua_pushstring(L, text);
    return 1;
}

static int widget_set_text(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    const char *text = c_string(L, 2);
    if (widget.slot) return write_slot_edit(L, window, widget.id, text);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!xui_window_set_text(window, widget.id, text)) return fail(L, "Could not set the widget text");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_set_edit_spans(lua_State *L)
{
    const bool reload = lua_toboolean(L, 3);
    const bool partial = !lua_isnoneornil(L, 4);
    xui_text_span dirty = {0};
    if (partial) {
        const lua_Integer first = luaL_checkinteger(L, 4), end = luaL_checkinteger(L, 5);
        luaL_argcheck(L, !reload && first >= 0 && end >= first && (uint64_t)end <= SIZE_MAX, 4, "invalid edit region");
        dirty = (xui_text_span){(size_t)first, (size_t)end};
    }
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    luaL_checktype(L, 2, LUA_TTABLE);
    lua_newtable(L);
    const int keep = lua_gettop(L);
    lua_newtable(L);
    lua_pushvalue(L, 2);
    lua_setfield(L, -2, "colors");
    xui_text_style style = {0};
    read_rich_colors(L, &style, keep, lua_gettop(L), 1, 2);
    if (!widget.slot || xui_window_closed(window) ||
        !xui_window_set_edit_spans_ex(window, widget.id, style.colors, style.color_count, reload, partial ? &dirty : NULL))
        return fail(L, "Cannot apply color ranges to this editor");
    lua_pushboolean(L, 1);
    return 1;
}

#ifdef _WIN32
#include <commctrl.h>

// A transient list owned by the top-level window. Never move focus out of
// the edit: the caller owns key bindings and can keep filtering while typing.
static const wchar_t list_property[] = L"xui.edit.list";

static LRESULT CALLBACK edit_list_proc(HWND list, UINT msg, WPARAM wp, LPARAM lp,
    UINT_PTR id, DWORD_PTR data)
{
    (void)id;
    HWND edit = (HWND)data;
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (msg == WM_LBUTTONDOWN) {
        LRESULT hit = SendMessageW(list, LB_ITEMFROMPOINT, 0, lp);
        if (!HIWORD(hit)) SetPropW(list, L"xui.choice", (HANDLE)(UINT_PTR)(LOWORD(hit)+1));
        return 0;
    }
    if (msg == WM_NCDESTROY && GetPropW(edit, list_property) == list)
        RemovePropW(edit, list_property);
    return DefSubclassProc(list, msg, wp, lp);
}

static int widget_poll_edit_pointer(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    size_t offset = 0;
    UINT message = xui_win32_poll_edit_pointer(xui_window_native_control(window, widget.id), &offset);
    if (!message) return 0;
    lua_pushstring(L, message == WM_MOUSEHOVER ? "hover" :
        message == WM_LBUTTONDOWN ? "control_click" : "leave");
    lua_pushinteger(L, (lua_Integer)offset);
    return 2;
}

static int widget_list_choice(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    HWND edit = xui_window_native_control(window, widget.id);
    HWND list = edit ? (HWND)GetPropW(edit, list_property) : NULL;
    if (!list) return 0;
    UINT_PTR choice = (UINT_PTR)RemovePropW(list, L"xui.choice");
    if (!choice) return 0;
    lua_pushinteger(L, (lua_Integer)choice);
    return 1;
}

static int widget_edit_list(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    HWND edit = xui_window_native_control(window, widget.id);
    if (!edit) return fail(L, "Expected a native edit");
    HWND list = (HWND)GetPropW(edit, list_property);
    if (lua_isnoneornil(L, 2)) {
        if (list) DestroyWindow(list);
        lua_pushboolean(L, true);
        return 1;
    }
    luaL_checktype(L, 2, LUA_TTABLE);
    const int rows = (int)lua_rawlen(L, 2);
    luaL_argcheck(L, rows > 0 && rows <= 512, 2, "expected 1 to 512 rows");
    const int selected = (int)luaL_checkinteger(L, 3);
    POINT pt;
    if (GetFocus() != edit || !GetCaretPos(&pt) || !ClientToScreen(edit, &pt))
        return fail(L, "Edit has no caret");
    if (!list) {
        list = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"LISTBOX", NULL,
            WS_POPUP | WS_BORDER | WS_VSCROLL | LBS_NOINTEGRALHEIGHT,
            0, 0, 0, 0, GetAncestor(edit, GA_ROOT), NULL, GetModuleHandleW(NULL), NULL);
        if (!list || !SetWindowSubclass(list, edit_list_proc, 1, (DWORD_PTR)edit) ||
            !SetPropW(edit, list_property, list)) {
            if (list) DestroyWindow(list);
            return fail(L, "Cannot create edit list");
        }
    }
    SendMessageW(list, WM_SETFONT, SendMessageW(edit, WM_GETFONT, 0, 0), FALSE);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (int i = 1; i <= rows; ++i) {
        lua_rawgeti(L, 2, i);
        const char *label = c_string(L, -1);
        wchar_t *wide = xui_utf8_to_utf16_alloc(label, strlen(label));
        LRESULT result = wide ? SendMessageW(list, LB_ADDSTRING, 0, (LPARAM)wide) : LB_ERR;
        free(wide);
        lua_pop(L, 1);
        if (result < 0) {
            DestroyWindow(list);
            return fail(L, "Cannot add list row");
        }
    }
    SendMessageW(list, LB_SETCURSEL, selected-1, 0);
    const int line = (int)SendMessageW(list, LB_GETITEMHEIGHT, 0, 0);
    MONITORINFO monitor = {0};
    monitor.cbSize = sizeof(monitor);
    GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &monitor);
    RECT area = monitor.rcWork;
    int height = line * (rows > 9 ? 9 : rows) + 2;
    int width = MulDiv(420, (int)GetDpiForWindow(edit), 96);
    int y = pt.y + line + 4;
    if (y + height > area.bottom) y = pt.y - height;
    if (pt.x + width > area.right) pt.x = area.right - width;
    SetWindowPos(list, HWND_TOP, pt.x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    lua_pushboolean(L, true);
    return 1;
}
#endif

static int widget_get_edit_selection(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    size_t start, end;
    if (!widget.slot || !xui_window_get_edit_selection(window, widget.id, &start, &end))
        return fail(L, "Could not read the native edit selection");
    lua_pushinteger(L, (lua_Integer)start);
    lua_pushinteger(L, (lua_Integer)end);
    return 2;
}

static int widget_set_edit_selection(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    const lua_Integer start = luaL_checkinteger(L, 2);
    const lua_Integer end = luaL_optinteger(L, 3, start);
    luaL_argcheck(L, start >= 0 && (lua_Unsigned)start <= SIZE_MAX, 2, "invalid selection start");
    luaL_argcheck(L, end >= start && (lua_Unsigned)end <= SIZE_MAX, 3, "invalid selection end");
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!widget.slot || !xui_window_set_edit_selection(window, widget.id, (size_t)start, (size_t)end))
        return fail(L, "Could not set the native edit selection");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_replace_selection(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    const char *text = c_string(L, 2);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    const bool changed = widget.slot && xui_window_replace_selection(window, widget.id, text);
    if (!changed) return fail(L, "Could not replace the native edit selection");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_get_value(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    const xui_layout_control_type type = xui_window_control_type(window, widget.id);
    if (type != XUI_LAYOUT_CONTROL_CHECKBOX && type != XUI_LAYOUT_CONTROL_SELECT)
        return fail(L, "The widget has no choice value");
    int value;
    if (!xui_window_get_value(window, widget.id, &value)) return fail(L, "Could not read the choice value");
    if (type == XUI_LAYOUT_CONTROL_CHECKBOX) lua_pushboolean(L, value);
    else lua_pushinteger(L, value);
    return 1;
}

static int widget_set_value(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    const xui_layout_control_type type = xui_window_control_type(window, widget.id);
    if (type != XUI_LAYOUT_CONTROL_CHECKBOX && type != XUI_LAYOUT_CONTROL_SELECT)
        return fail(L, "The widget has no choice value");
    int value;
    if (type == XUI_LAYOUT_CONTROL_CHECKBOX) {
        luaL_checktype(L, 2, LUA_TBOOLEAN);
        value = lua_toboolean(L, 2);
    } else {
        const lua_Integer index = luaL_checkinteger(L, 2);
        const int count = xui_window_select_count(window, widget.id);
        if (count < 0) return fail(L, "Could not read the select items");
        luaL_argcheck(L, index >= 0 && index <= count, 2, "index out of range");
        value = (int)index;
    }
    const bool changed = xui_window_set_value(window, widget.id, value);
    if (!changed) return fail(L, "Could not set the choice value");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_set_items(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (xui_window_control_type(window, widget.id) != XUI_LAYOUT_CONTROL_SELECT)
        return fail(L, "The widget is not a select");
    luaL_checktype(L, 2, LUA_TTABLE);
    const lua_Unsigned count = lua_rawlen(L, 2);
    luaL_argcheck(L, count <= XUI_LAYOUT_MAX_SELECT_ITEMS, 2, "too many select items");
    const lua_Integer selected = luaL_optinteger(L, 3, 0);
    luaL_argcheck(L, selected >= 0 && (lua_Unsigned)selected <= count, 3, "index out of range");

    const char **items = lua_newuserdatauv(L, (size_t)count * sizeof(*items), 0);
    lua_createtable(L, (int)count, 0);
    const int labels = lua_gettop(L);
    for (lua_Unsigned i = 0; i < count; ++i) {
        luaL_argcheck(L, lua_rawgeti(L, 2, (lua_Integer)i + 1) == LUA_TSTRING, 2, "expected string select items");
        items[i] = c_string(L, -1);
        lua_rawseti(L, labels, (lua_Integer)i + 1);
    }
    const bool changed = xui_window_set_items(window, widget.id, items, (size_t)count, (int)selected);
    if (!changed) return fail(L, "Could not replace the select items");
    lua_pushboolean(L, true);
    return 1;
}

static int step(lua_State *L)
{
    xui_window *window = get_window(L);
    const lua_Integer timeout_ms = luaL_optinteger(L, 2, 0);
    luaL_argcheck(L, timeout_ms >= 0 && timeout_ms <= INT_MAX, 2, "invalid timeout");
    char error[160];
    if (!xui_window_step(window, (int)timeout_ms, error, sizeof(error))) return fail(L, error);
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

static int push_shortcuts(lua_State *L)
{
    xui_window *window = get_window(L);
    xui_widget_id focus = XUI_INVALID_WIDGET;
    if (!lua_isnoneornil(L, 2)) {
        const lua_widget *widget = luaL_checkudata(L, 2, widget_type);
        lua_getiuservalue(L, 2, 1);
        luaL_argcheck(L, lua_rawequal(L, 1, -1), 2, "expected widget from this window");
        focus = widget->id;
    }
    lua_pushboolean(L, xui_window_push_shortcuts(window, focus));
    return 1;
}

static int pop_shortcuts(lua_State *L)
{
    lua_pushboolean(L, xui_window_pop_shortcuts(get_window(L)));
    return 1;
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
        xui_window_primary_modifier()
    };
    xui_window *window = get_window(L);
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
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    xui_widget_id edit = XUI_INVALID_WIDGET;
    if (!lua_isnoneornil(L, 5)) {
        edit = xui_window_find_slot(window, c_string(L, 5));
        if (edit == XUI_INVALID_WIDGET) return fail(L, "Unknown edit slot");
    }
    if (!xui_window_set_shortcut(window, key, modifiers, action, edit))
        return fail(L, "Could not allocate shortcut");
    lua_pushboolean(L, true);
    return 1;
}

static int window_set_file_drop_target(lua_State *L)
{
    xui_window *window = get_window(L);
    xui_widget_id id = XUI_INVALID_WIDGET;
    if (!lua_isnoneornil(L, 2)) {
        id = xui_window_find(window, c_string(L, 2));
        if (id == XUI_INVALID_WIDGET) return fail(L, "Unknown file drop target");
    }
    if (!xui_window_set_file_drop_target(window, id)) return fail(L, "Could not set file drop target");
    lua_pushboolean(L, true);
    return 1;
}

static int poll_event(lua_State *L)
{
    xui_window *window = get_window(L);
    xui_window_event value;
    if (!xui_window_poll_event(window, &value)) return 0;
    const xui_window_event *event = &value;
    lua_createtable(L, 0, event->kind == XUI_WINDOW_WIDGET ? 6 : 3);
    switch (event->kind) {
    case XUI_WINDOW_WIDGET:
        push_widget_event(L, &event->data);
        break;
    case XUI_WINDOW_RESIZE:
        lua_pushliteral(L, "resize");
        lua_setfield(L, -2, "type");
        lua_pushnumber(L, event->viewport.width);
        lua_setfield(L, -2, "width");
        lua_pushnumber(L, event->viewport.height);
        lua_setfield(L, -2, "height");
        break;
    case XUI_WINDOW_SPLITTER_CHANGE:
        lua_pushliteral(L, "splitter_change");
        lua_setfield(L, -2, "type");
        break;
    case XUI_WINDOW_CLOSE_REQUEST:
        lua_pushliteral(L, "close_request");
        lua_setfield(L, -2, "type");
        break;
    case XUI_WINDOW_CLOSE:
        lua_pushliteral(L, "close");
        lua_setfield(L, -2, "type");
        break;
    case XUI_WINDOW_SHORTCUT:
        lua_pushliteral(L, "shortcut");
        lua_setfield(L, -2, "type");
        lua_pushstring(L, event->data.name);
        lua_setfield(L, -2, "action");
        if (event->data.id) {
            lua_pushstring(L, event->data.id);
            lua_setfield(L, -2, "id");
        }
        break;
    case XUI_WINDOW_CONTEXT_MENU:
    case XUI_WINDOW_FILE_DRAG_ENTER:
    case XUI_WINDOW_FILE_DRAG_LEAVE:
    case XUI_WINDOW_FILE_DROP:
        if (event->kind == XUI_WINDOW_CONTEXT_MENU) {
            lua_pushstring(L, event->data.id);
            lua_setfield(L, -2, "id");
            lua_pushstring(L, event->data.node_id);
            lua_setfield(L, -2, "node_id");
            lua_pushliteral(L, "context_menu");
        }
        else if (event->kind == XUI_WINDOW_FILE_DRAG_ENTER) lua_pushliteral(L, "file_drag_enter");
        else if (event->kind == XUI_WINDOW_FILE_DRAG_LEAVE) lua_pushliteral(L, "file_drag_leave");
        else {
            lua_pushstring(L, event->data.text);
            lua_setfield(L, -2, "path");
            lua_pushliteral(L, "file_drop");
        }
        lua_setfield(L, -2, "type");
        lua_pushnumber(L, event->viewport.x);
        lua_setfield(L, -2, "x");
        lua_pushnumber(L, event->viewport.y);
        lua_setfield(L, -2, "y");
        break;
    }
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

static int show_popup_menu(lua_State *L, bool anchored)
{
    xui_window *window = get_window(L);
    luaL_checktype(L, 2, LUA_TTABLE);
    const lua_Unsigned count = lua_rawlen(L, 2);
    luaL_argcheck(L, count > 0 && count <= 256, 2, "expected 1 to 256 menu items");
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    xui_widget_id anchor = XUI_INVALID_WIDGET;
    xui_popup_alignment alignment = XUI_POPUP_ALIGN_LEFT;
    xui_point point = {0};
    if (anchored) {
        static const char *const alignments[] = {"left", "right", NULL};
        anchor = xui_window_find(window, c_string(L, 3));
        alignment = (xui_popup_alignment)luaL_checkoption(L, 4, "left", alignments);
        if (anchor == XUI_INVALID_WIDGET) return fail(L, "Could not find the menu anchor widget");
    } else {
        const lua_Number x = luaL_checknumber(L, 3), y = luaL_checknumber(L, 4);
        float width, height;
        if (!xui_window_size(window, &width, &height)) return fail(L, "The window has no bounds");
        luaL_argcheck(L, x >= 0 && x <= width, 3, "outside window");
        luaL_argcheck(L, y >= 0 && y <= height, 4, "outside window");
        point = (xui_point){(float)x, (float)y};
    }

    xui_popup_item *items = lua_newuserdatauv(L, (size_t)count * sizeof(*items), 0);
    lua_createtable(L, (int)count, 0);
    const int labels = lua_gettop(L);
    for (lua_Unsigned i = 0; i < count; ++i) {
        const int kind = lua_rawgeti(L, 2, (lua_Integer)i + 1);
        xui_popup_item item = {0};
        if (kind == LUA_TTABLE) {
            const int index = lua_gettop(L);
            raw_field(L, index, "label");
            luaL_argcheck(L, lua_type(L, -1) == LUA_TSTRING, 2, "expected a menu item label");
            item.label = c_string(L, -1);
            lua_rawseti(L, labels, (lua_Integer)i + 1);
            item.enabled = menu_option(L, index, "enabled", true);
            item.checked = menu_option(L, index, "checked", false);
        } else if (kind == LUA_TSTRING) {
            item.label = c_string(L, -1);
            item.enabled = true;
            lua_pushvalue(L, -1);
            lua_rawseti(L, labels, (lua_Integer)i + 1);
        } else {
            luaL_argcheck(L, kind == LUA_TBOOLEAN && !lua_toboolean(L, -1), 2,
                "expected a label, an item table, or false for a separator");
        }
        luaL_argcheck(L, !item.label || *item.label, 2, "expected a nonempty menu label");
        items[i] = item;
        lua_pop(L, 1);
    }
    size_t selected = 0;
    const xui_window_result result = anchored
        ? xui_window_popup_menu_at(window, anchor, alignment, items, (size_t)count, &selected)
        : xui_window_popup_menu(window, point, items, (size_t)count, &selected);
    if (result == XUI_WINDOW_ERROR) return fail(L, "Could not show the native menu");
    if (result == XUI_WINDOW_OK) lua_pushinteger(L, (lua_Integer)selected);
    else lua_pushnil(L);
    return 1;
}

static int popup_menu(lua_State *L) { return show_popup_menu(L, false); }
static int popup_menu_at(lua_State *L) { return show_popup_menu(L, true); }

static int should_close(lua_State *L)
{
    lua_pushboolean(L, xui_window_closed(get_window(L)));
    return 1;
}

static int get_placement(lua_State *L)
{
    xui_window_placement p;
    if (!xui_window_get_placement(get_window(L), &p)) return fail(L, "Window placement unavailable");
    lua_createtable(L, 0, 5);
    lua_pushinteger(L, p.x); lua_setfield(L, -2, "x");
    lua_pushinteger(L, p.y); lua_setfield(L, -2, "y");
    lua_pushinteger(L, p.width); lua_setfield(L, -2, "width");
    lua_pushinteger(L, p.height); lua_setfield(L, -2, "height");
    lua_pushboolean(L, p.maximized); lua_setfield(L, -2, "maximized");
    return 1;
}

static int placement_field(lua_State *L, const char *key)
{
    lua_getfield(L, 2, key);
    lua_Integer value = luaL_checkinteger(L, -1);
    luaL_argcheck(L, value >= INT_MIN && value <= INT_MAX, 2, "placement out of range");
    lua_pop(L, 1);
    return (int)value;
}

static int set_placement(lua_State *L)
{
    luaL_checktype(L, 2, LUA_TTABLE);
    xui_window_placement p = {0};
    p.x = placement_field(L, "x");
    p.y = placement_field(L, "y");
    p.width = placement_field(L, "width");
    p.height = placement_field(L, "height");
    lua_getfield(L, 2, "maximized");
    p.maximized = lua_toboolean(L, -1);
    lua_pushboolean(L, xui_window_set_placement(get_window(L), &p));
    return 1;
}

static int app_dir(lua_State *L, int kind)
{
    char path[32768];
    const char *name = kind >= 2 ? luaL_checkstring(L, 1) : NULL;
    bool ok = kind == 0 ? xui_app_executable_dir(path, sizeof(path)) :
              kind == 1 ? xui_app_resource_dir(path, sizeof(path)) :
              kind == 2 ? xui_app_config_dir(name, path, sizeof(path)) :
                          xui_app_cache_dir(name, path, sizeof(path));
    if (!ok) return fail(L, "Application directory unavailable");
    lua_pushstring(L, path);
    return 1;
}

static int executable_dir(lua_State *L) { return app_dir(L, 0); }
static int resource_dir(lua_State *L) { return app_dir(L, 1); }
static int config_dir(lua_State *L) { return app_dir(L, 2); }
static int cache_dir(lua_State *L) { return app_dir(L, 3); }
static int is_bundle(lua_State *L) { lua_pushboolean(L, xui_app_is_bundle()); return 1; }
static int app_message(lua_State *L)
{
    static const char *const kinds[] = {"information", "warning", "error", "confirm", NULL};
    const char *title = luaL_checkstring(L, 1);
    const char *text = luaL_checkstring(L, 2);
    int kind = luaL_checkoption(L, 3, "information", kinds);
    lua_pushboolean(L, xui_app_message(title, text, (xui_message_kind)kind));
    return 1;
}

static int window_size(lua_State *L)
{
    xui_window *window = get_window(L);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    float width, height;
    if (!xui_window_size(window, &width, &height)) return fail(L, "The window has no bounds");
    lua_pushnumber(L, width);
    lua_pushnumber(L, height);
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

static int window_path_dialog(lua_State *L, xui_dialog_kind kind)
{
    xui_window *window = get_window(L);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    xui_dialog_options options = {0};
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        options.title = dialog_option(L, "title");
        options.directory = dialog_option(L, "directory");
        if (kind == XUI_DIALOG_SAVE) options.name = dialog_option(L, "name");
    }
    char *path;
    char error[160];
    const xui_window_result result = xui_window_pick_path(window, kind, &options, &path, error, sizeof(error));
    if (result == XUI_WINDOW_ERROR) return fail(L, error);
    if (result == XUI_WINDOW_NO_RESULT) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L, path);
    xui_window_free_text(path);
    return 1;
}

static int window_open_file(lua_State *L) { return window_path_dialog(L, XUI_DIALOG_OPEN); }
static int window_save_file(lua_State *L) { return window_path_dialog(L, XUI_DIALOG_SAVE); }
static int window_select_folder(lua_State *L) { return window_path_dialog(L, XUI_DIALOG_FOLDER); }

typedef struct {
    lua_State *lua;
    int top;
} lua_form_submit;

typedef struct {
    const char *const *values;
    size_t count;
} lua_form_values;

static int call_form_submit(lua_State *L)
{
    const lua_form_values *submission = lua_touserdata(L, 2);
    lua_pushvalue(L, 1);
    lua_createtable(L, (int)submission->count, 0);
    for (size_t i = 0; i < submission->count; ++i) {
        lua_pushstring(L, submission->values[i]);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    lua_call(L, 1, 1);
    return 1;
}

static const char *run_lua_form_callback(void *context, int callback, const char *const *values, size_t count)
{
    const lua_form_submit *submit = context;
    lua_State *L = submit->lua;
    lua_settop(L, submit->top);
    const lua_form_values submission = {values, count};
    lua_pushcfunction(L, call_form_submit);
    lua_pushvalue(L, callback);
    lua_pushlightuserdata(L, (void *)&submission);
    const int result = lua_pcall(L, 2, 1, 0);
    if (result == LUA_OK && lua_isnil(L, -1)) return NULL;
    const char *error = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : NULL;
    return error ? error : "Could not submit form";
}

static const char *submit_lua_form(void *context, const char *const *values, size_t count)
{
    return run_lua_form_callback(context, 3, values, count);
}

static const char *preview_lua_form(void *context, const char *const *values, size_t count)
{
    return run_lua_form_callback(context, 4, values, count);
}

static bool form_flag(lua_State *L, int object, const char *name)
{
    lua_getfield(L, object, name);
    if (!lua_isnil(L, -1)) luaL_checktype(L, -1, LUA_TBOOLEAN);
    const bool enabled = lua_toboolean(L, -1);
    lua_pop(L, 1);
    return enabled;
}

static const char *retained_string(lua_State *L, int table, const char *name, int strings, bool optional)
{
    lua_getfield(L, table, name);
    if (optional && lua_isnil(L, -1)) {
        lua_pop(L, 1);
        return NULL;
    }
    const char *value = c_string(L, -1);
    // The callback may change the supplied tables and run the collector.
    lua_rawseti(L, strings, (lua_Integer)lua_rawlen(L, strings) + 1);
    return value;
}

static void read_form_choices(lua_State *L, xui_form_field *field, int strings)
{
    if (lua_isnil(L, -1)) return;
    luaL_checktype(L, -1, LUA_TTABLE);
    const int choices = lua_gettop(L);
    const size_t count = lua_rawlen(L, choices);
    luaL_argcheck(L, count > 0 && count <= XUI_LAYOUT_MAX_SELECT_ITEMS, 2, "invalid form option count");
    xui_form_option *options = lua_newuserdatauv(L, count * sizeof(*options), 0);
    lua_rawseti(L, strings, (lua_Integer)lua_rawlen(L, strings) + 1);
    for (size_t i = 0; i < count; ++i) {
        lua_rawgeti(L, choices, (lua_Integer)i + 1);
        luaL_checktype(L, -1, LUA_TTABLE);
        const int option = lua_gettop(L);
        options[i] = (xui_form_option){retained_string(L, option, "label", strings, false),
            retained_string(L, option, "value", strings, false)};
        lua_pop(L, 1);
    }
    field->options = options;
    field->option_count = count;
}

static int window_show_form(lua_State *L)
{
    xui_window *window = get_window(L);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    luaL_checktype(L, 2, LUA_TTABLE);
    if (!lua_isnoneornil(L, 3)) luaL_checktype(L, 3, LUA_TFUNCTION);
    lua_settop(L, 3);
    lua_getfield(L, 2, "preview");
    if (!lua_isnil(L, 4)) luaL_checktype(L, 4, LUA_TFUNCTION);
    lua_newtable(L);
    const int strings = lua_gettop(L);
    xui_form form = {
        .title = retained_string(L, 2, "title", strings, false),
        .accept = retained_string(L, 2, "accept", strings, false),
        .cancel = retained_string(L, 2, "cancel", strings, false),
        .alternate = retained_string(L, 2, "alternate", strings, true),
        .confirm_alternate = retained_string(L, 2, "confirm_alternate", strings, true),
        .apply = retained_string(L, 2, "apply", strings, true),
        .reset = retained_string(L, 2, "reset", strings, true),
        .preview_on_enter = form_flag(L, 2, "preview_on_enter"),
        .detail = retained_string(L, 2, "detail", strings, true),
        .default_cancel = form_flag(L, 2, "default_cancel"),
    };
    xui_form_field fields[XUI_FORM_MAX_FIELDS] = {0};
    lua_getfield(L, 2, "fields");
    if (!lua_isnil(L, -1)) {
        luaL_checktype(L, -1, LUA_TTABLE);
        const int list = lua_gettop(L);
        form.field_count = lua_rawlen(L, list);
        luaL_argcheck(L, form.field_count <= XUI_FORM_MAX_FIELDS, 2, "too many form fields");
        for (size_t i = 0; i < form.field_count; ++i) {
            lua_rawgeti(L, list, (lua_Integer)i + 1);
            luaL_checktype(L, -1, LUA_TTABLE);
            const int field = lua_gettop(L);
            fields[i].label = retained_string(L, field, "label", strings, false);
            fields[i].value = retained_string(L, field, "value", strings, true);
            fields[i].password = form_flag(L, field, "password");
            fields[i].color_swatch = form_flag(L, field, "color_swatch");
            fields[i].reset_value = retained_string(L, field, "reset_value", strings, true);
            lua_getfield(L, field, "options");
            read_form_choices(L, &fields[i], strings);
            lua_pop(L, 2);
        }
    }
    lua_pop(L, 1);
    form.fields = fields;
    lua_form_submit context = {L, lua_gettop(L)};
    if (!lua_isnil(L, 3)) form.submit = submit_lua_form;
    if (!lua_isnil(L, 4)) form.preview = preview_lua_form;
    form.context = &context;
    // A submit callback can access the window, but cannot destroy its modal owner.
    xui_window **handle = window_handle(L);
    if (*handle != window) return fail(L, "The xui window was closed while preparing the form");
    const bool already_open = lua_getiuservalue(L, 1, 1) == LUA_TBOOLEAN && lua_toboolean(L, -1);
    lua_pop(L, 1);
    if (already_open) return fail(L, "This window already has a form");
    lua_pushboolean(L, true);
    lua_setiuservalue(L, 1, 1);
    char error[168];
    const xui_form_result result = xui_window_show_form(window, &form, error, sizeof(error));
    lua_settop(L, context.top);
    lua_pushnil(L);
    lua_setiuservalue(L, 1, 1);
    if (result == XUI_FORM_ERROR) return fail(L, error);
    if (result == XUI_FORM_ACCEPTED) lua_pushliteral(L, "accepted");
    else if (result == XUI_FORM_ALTERNATE) lua_pushliteral(L, "alternate");
    else lua_pushnil(L);
    return 1;
}

static int window_get_clipboard(lua_State *L)
{
    xui_window *window = get_window(L);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    char *text;
    const xui_window_result result = xui_window_get_clipboard(window, &text);
    if (result == XUI_WINDOW_ERROR) return fail(L, "Could not read xui clipboard text");
    if (result == XUI_WINDOW_NO_RESULT) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushstring(L, text);
    xui_window_free_text(text);
    return 1;
}

static int window_set_clipboard(lua_State *L)
{
    xui_window *window = get_window(L);
    luaL_checktype(L, 2, LUA_TSTRING);
    const char *text = c_string(L, 2);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!xui_window_set_clipboard(window, text)) return fail(L, "Could not write xui clipboard text");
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
    THEME_COLOR(xui_tree_style, text_selection),
    {NULL, 0, false},
};
static const theme_field control_fields[] = {
    THEME_COLOR(xui_control_style, outline),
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
    {"control", offsetof(xui_theme, control), control_fields},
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

static int window_set_form_style(lua_State *L)
{
    xui_form_style style;
    xui_form_style *custom = NULL;
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        const struct { const char *name; xui_color *color; } fields[] = {
            {"background", &style.background}, {"text", &style.text}, {"heading", &style.heading},
            {"outline", &style.outline}, {"button", &style.button}, {"button_pressed", &style.button_pressed},
            {"focus", &style.focus}, {"field", &style.field},
        };
        for (size_t i = 0; i < sizeof(fields) / sizeof(*fields); ++i) {
            raw_field(L, 2, fields[i].name);
            if (!read_theme_color(L, fields[i].color))
                return luaL_error(L, "form style %s must be #RRGGBB or #RRGGBBAA", fields[i].name);
            lua_pop(L, 1);
        }
        custom = &style;
    }
    if (!xui_window_set_form_style(get_window(L), custom)) return fail(L, "The xui window is closed");
    lua_pushboolean(L, true);
    return 1;
}

static int widget_set_color(lua_State *L)
{
    lua_widget widget;
    xui_window *window = widget_window(L, &widget);
    lua_settop(L, 2);
    xui_color color;
    luaL_argcheck(L, read_theme_color(L, &color), 2, "expected #RRGGBB or #RRGGBBAA");
    if (!xui_window_set_color(window, widget.id, color)) return fail(L, "Could not set widget color");
    lua_pushboolean(L, true);
    return 1;
}

static int window_set_background(lua_State *L)
{
    lua_settop(L, 2);
    xui_color color;
    luaL_argcheck(L, read_theme_color(L, &color), 2, "expected #RRGGBB or #RRGGBBAA");
    if (!xui_window_set_color(get_window(L), XUI_ROOT, color)) return fail(L, "Could not set the window background");
    lua_pushboolean(L, true);
    return 1;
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

static bool read_layout_style_size(lua_State *L, int entry, const char *name, float *out)
{
    lua_getfield(L, entry, name);
    const bool present = !lua_isnil(L, -1);
    if (present) {
        const lua_Number size = lua_tonumber(L, -1);
        luaL_argcheck(L, lua_type(L, -1) == LUA_TNUMBER && isfinite(size) && size >= 0 &&
            size <= FLT_MAX, 2, "layout style sizes must be finite and nonnegative");
        *out = (float)size;
    }
    lua_pop(L, 1);
    return present;
}

static int window_apply_layout_styles(lua_State *L)
{
    luaL_checktype(L, 2, LUA_TTABLE);
    const size_t count = lua_rawlen(L, 2);
    luaL_argcheck(L, count <= 4096, 2, "too many layout styles");
    xui_layout_style *styles = lua_newuserdatauv(L, count * sizeof(*styles), 0);
    lua_newtable(L);
    const int keys = lua_gettop(L);
    for (size_t i = 0; i < count; ++i) {
        lua_rawgeti(L, 2, (lua_Integer)i + 1);
        luaL_checktype(L, -1, LUA_TTABLE);
        const int entry = lua_gettop(L);
        xui_layout_style *style = &styles[i];
        *style = (xui_layout_style){.name = retained_string(L, entry, "name", keys, false)};
        lua_getfield(L, entry, "color");
        lua_getfield(L, entry, "button");
        lua_getfield(L, entry, "edit");
        const bool color = !lua_isnil(L, -3), button = !lua_isnil(L, -2), edit = !lua_isnil(L, -1);
        luaL_argcheck(L, color + button + edit == 1, 2, "expected one color, button or edit style per entry");
        if (color) {
            style->kind = XUI_STYLE_COLOR;
            lua_pushvalue(L, -3);
            luaL_argcheck(L, read_theme_color(L, &style->value.color), 2, "invalid layout style color");
            lua_pop(L, 1);
        } else if (button) {
            style->kind = XUI_STYLE_BUTTON;
            style->value.button = xui_default_button_style();
            lua_pushvalue(L, -2);
            patch_theme_group(L, "button", button_fields, (unsigned char *)&style->value.button);
            lua_pop(L, 1);
        } else {
            style->kind = XUI_STYLE_EDIT;
            luaL_checktype(L, -1, LUA_TTABLE);
            lua_getfield(L, -1, "background");
            lua_getfield(L, -2, "text");
            luaL_argcheck(L, read_theme_color(L, &style->value.edit.text), 2, "invalid edit text color");
            lua_pop(L, 1);
            luaL_argcheck(L, read_theme_color(L, &style->value.edit.background), 2, "invalid edit background color");
            lua_pop(L, 1);
        }
        style->has_radius = read_layout_style_size(L, entry, "radius", &style->radius);
        if (read_layout_style_size(L, entry, "text_size", &style->label_text_size))
            luaL_argcheck(L, style->label_text_size > 0, 2, "label text_size must be positive");
        lua_getfield(L, entry, "frame");
        if (!lua_isnil(L, -1)) {
            luaL_checktype(L, -1, LUA_TTABLE);
            luaL_argcheck(L, read_layout_style_size(L, lua_gettop(L), "width", &style->frame_width) &&
                style->frame_width > 0, 2, "frame width must be positive");
            lua_getfield(L, -1, "color");
            luaL_argcheck(L, read_theme_color(L, &style->frame_color), 2, "invalid frame color");
            lua_pop(L, 1);
        }
        lua_settop(L, keys);
    }
    char error[168];
    if (!xui_window_apply_layout_styles(get_window(L), styles, count, error, sizeof(error))) return fail(L, error);
    lua_pushboolean(L, true);
    return 1;
}

static int window_get_theme(lua_State *L)
{
    xui_window *window = get_window(L);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    xui_theme theme;
    if (!xui_window_get_theme(window, &theme)) return fail(L, "Could not read the window theme");
    lua_createtable(L, 0, sizeof(theme_groups) / sizeof(theme_groups[0]));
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
    xui_window *window = get_window(L);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    xui_theme theme;
    if (!xui_window_get_theme(window, &theme)) return fail(L, "Could not read the window theme");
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
    if (!xui_window_set_theme(window, reset ? NULL : &theme))
        return luaL_argerror(L, 2, "theme text sizes must be positive and tree row_height must be at least 1");
    lua_pushboolean(L, true);
    return 1;
}

static int window_set_frame_colors(lua_State *L)
{
    static const char *const names[] = {"caption", "text", "border"};
    xui_window *window = get_window(L);
    xui_color values[3];
    const xui_color *colors[3] = {0};
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        lua_pushnil(L);
        while (lua_next(L, 2)) {
            size_t index = 0;
            while (index < sizeof(names) / sizeof(names[0]) && !theme_key(L, -2, names[index])) ++index;
            if (index == sizeof(names) / sizeof(names[0])) return luaL_argerror(L, 2, "unknown frame color");
            if (!read_theme_color(L, &values[index]))
                return luaL_error(L, "frame color %s must be #RRGGBB or #RRGGBBAA", names[index]);
            colors[index] = &values[index];
            lua_pop(L, 1);
        }
    }
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    if (!xui_window_set_frame_colors(window, colors[0], colors[1], colors[2]))
        return fail(L, "Native frame colors are unavailable or could not be applied");
    lua_pushboolean(L, true);
    return 1;
}

static int window_set_title_bar(lua_State *L)
{
    xui_window *window = get_window(L);
    luaL_checktype(L, 2, LUA_TTABLE);
    static const char *const names[] = {"drag", "minimize", "maximize", "close"};
    xui_widget_id ids[4];
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        raw_field(L, 2, names[i]);
        luaL_argcheck(L, lua_type(L, -1) == LUA_TSTRING, 2, "expected a widget ID for each title bar field");
        ids[i] = xui_window_find(window, c_string(L, -1));
        lua_pop(L, 1);
    }
    const xui_window_title_bar bar = {ids[0], ids[1], ids[2], ids[3]};
    if (!xui_window_set_title_bar(window, &bar))
        return fail(L, "Could not install the Win32 title bar");
    lua_pushboolean(L, true);
    return 1;
}

static int defer_close(lua_State *L)
{
    luaL_checktype(L, 2, LUA_TBOOLEAN);
    lua_pushboolean(L, xui_window_defer_close(get_window(L), lua_toboolean(L, 2)));
    return 1;
}

static int close_window(lua_State *L)
{
    xui_window **handle = window_handle(L);
    const bool has_form = lua_getiuservalue(L, 1, 1) == LUA_TBOOLEAN && lua_toboolean(L, -1);
    lua_pop(L, 1);
    if (has_form) return fail(L, "Cannot close a window from its form callback");
    xui_window_destroy(*handle);
    *handle = NULL;
    return 0;
}

#ifdef _WIN32
__declspec(dllexport)
#endif
int luaopen_xui(lua_State *L)
{
#if defined(_WIN32) || defined(__APPLE__)
    register_image_pixels(L);
    luaL_newmetatable(L, texture_type);
    lua_pushcfunction(L, destroy_texture);
    lua_setfield(L, -2, "__gc");
    lua_pop(L, 1);
#endif
    static const luaL_Reg methods[] = {
        {"defer_close", defer_close},
        {"step", step}, {"should_close", should_close}, {"close", close_window}, {"size", window_size},
        {"get_placement", get_placement}, {"set_placement", set_placement},
        {"load_layout", load_layout}, {"load_layout_file", load_layout_file},
        {"find", find_widget}, {"set_text", set_text}, {"poll_event", poll_event},
        {"set_file_drop_target", window_set_file_drop_target},
        {"set_tree_nodes", set_tree_nodes}, {"attach_edit", attach_edit}, {"get_edit_text", get_edit_text},
        {"set_edit_text", set_edit_text}, {"set_shortcut", set_shortcut},
        {"push_shortcuts", push_shortcuts}, {"pop_shortcuts", pop_shortcuts},
        {"attach_splitter", attach_splitter}, {"set_splitter_position", set_splitter_position},
        {"set_splitter_collapsed", set_splitter_collapsed},
        {"popup_menu", popup_menu}, {"popup_menu_at", popup_menu_at}, {"show_form", window_show_form},
        {"set_form_style", window_set_form_style}, {"set_background", window_set_background},
        {"get_theme", window_get_theme}, {"set_theme", window_set_theme},
        {"apply_layout_styles", window_apply_layout_styles},
        {"set_frame_colors", window_set_frame_colors},
        {"set_title_bar", window_set_title_bar},
        {"open_file", window_open_file}, {"save_file", window_save_file}, {"select_folder", window_select_folder},
        {"get_clipboard", window_get_clipboard}, {"set_clipboard", window_set_clipboard},
#if defined(_WIN32) || defined(__APPLE__)
        {"create_texture", window_create_texture}, {"image_texture", window_image_texture},
        {"enable_image_paste", window_enable_image_paste}, {"take_image_paste", window_take_image_paste},
#endif
        {NULL, NULL},
    };
    static const luaL_Reg widget_methods[] = {
        {"set_color", widget_set_color},
        {"bounds", widget_bounds}, {"set_bounds", widget_set_bounds}, {"node_bounds", widget_node_bounds},
        {"set_layout_insets", widget_set_layout_insets},
#if defined(_WIN32) || defined(__APPLE__)
        {"set_image", widget_set_image}, {"set_image_fit", widget_set_image_fit}, {"image_bounds", widget_image_bounds},
#endif
        {"set_visible", widget_set_visible}, {"focus", widget_focus},
        {"has_focus", widget_has_focus},
        {"set_enabled", widget_set_enabled}, {"is_enabled", widget_is_enabled},
        {"set_focus_enabled", widget_set_focus_enabled},
        {"get_text", widget_get_text}, {"set_text", widget_set_text}, {"attach_edit", widget_attach_edit},
        {"set_edit_spans", widget_set_edit_spans},
#ifdef _WIN32
        {"poll_edit_pointer", widget_poll_edit_pointer},
        {"edit_list", widget_edit_list}, {"list_choice", widget_list_choice},
#endif
        {"get_edit_selection", widget_get_edit_selection}, {"set_edit_selection", widget_set_edit_selection},
        {"replace_selection", widget_replace_selection},
        {"get_value", widget_get_value}, {"set_value", widget_set_value}, {"set_items", widget_set_items},
        {"set_nodes", widget_set_nodes}, {"refresh_nodes", widget_refresh_nodes},
        {"patch_code_nodes", widget_patch_code_nodes}, {"set_rich_nodes", widget_set_rich_nodes}, {"scroll_position", widget_scroll_position},
        {"scroll_to", widget_scroll_to}, {"get_selected_text", widget_get_selected_text},
        {"set_tree_copy_enabled", widget_set_tree_copy_enabled},
        {"set_folder_icons", widget_set_folder_icons},
        {"get_selection", widget_get_selection}, {"set_selection", widget_set_selection}, {NULL, NULL},
    };
    static const luaL_Reg module[] = {
        {"open", open_window},
        {"executable_dir", executable_dir}, {"resource_dir", resource_dir},
        {"config_dir", config_dir}, {"cache_dir", cache_dir}, {"is_bundle", is_bundle}, {"message", app_message},
        {"json_encode", lua_json_encode}, {"json_decode", lua_json_decode}, {"json_array", lua_json_array},
        {"layout_metadata", lua_layout_metadata}, {"read_layout_file", lua_read_layout_file}, {"save_layout_file", lua_save_layout_file},
#if defined(_WIN32) || defined(__APPLE__)
        {"read_image_file", _xui_lua_read_image_file},
#endif
        {NULL, NULL},
    };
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
    register_json_types(L);
    luaL_newlib(L, module);
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "splitter_change_events");
    xui_lua_open_markdown(L);
    lua_setfield(L, -2, "markdown");
    lua_pushlightuserdata(L, &json_null_token);
    lua_setfield(L, -2, "json_null");
    return 1;
}
