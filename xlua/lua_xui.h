#ifndef XUI_LUA_H
#define XUI_LUA_H

#include "../xui.h"

typedef struct lua_State lua_State;

int luaopen_xui(lua_State *lua);
/* After loading xui, push an empty userdata that will own the assigned window. */
xui_window **xui_lua_window_handle(lua_State *lua);
#ifdef __APPLE__
bool xui_lua_push_metal_texture(lua_State *lua, int owner, const void *rgba,
    size_t length, uint32_t width, uint32_t height, uint32_t pitch);
#endif
#ifdef _WIN32
/* Push an owning texture userdata. Images and rich rows borrow the texture. */
bool xui_lua_push_win32_texture(lua_State *lua, xui_window *window, const void *rgba,
    size_t length, uint32_t width, uint32_t height, uint32_t pitch);
#endif
#if defined(_WIN32) || defined(__APPLE__)
int _xui_lua_take_image_paste(lua_State *lua, xui_window *window, xui_widget_id target);
int _xui_lua_image_texture(lua_State *lua, int owner, int index);
int _xui_lua_read_image_file(lua_State *lua);
#endif

#endif
