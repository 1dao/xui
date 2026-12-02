#ifndef XUI_LUA_H
#define XUI_LUA_H

#include "../xui.h"

typedef struct lua_State lua_State;

int luaopen_xui(lua_State *lua);
/* After loading xui, push an empty userdata that will own the assigned window. */
xui_window **xui_lua_window_handle(lua_State *lua);

#endif
