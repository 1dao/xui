#ifndef XUI_LUA_STATIC
#define LUA_BUILD_AS_DLL
#endif
#include "minilua.h"
#include "examples/win32_chat.h"

static const char chat_type[] = "xui.chat";

typedef struct {
    xui_win32_chat *chat;
    lua_State *active;
    int self;
} lua_chat;

static int fail(lua_State *L, const char *message)
{
    lua_pushnil(L);
    lua_pushstring(L, message);
    return 2;
}

static bool settings(void *context, const char *request, size_t size, xui_chat_bytes_fn send, void *receiver)
{
    lua_chat *chat = context;
    lua_State *L = chat->active;
    if (!L || !lua_checkstack(L, 3)) return false;
    lua_getiuservalue(L, chat->self, 1);
    lua_pushlstring(L, request, size);
    const int status = lua_pcall(L, 1, 1, 0);
    bool delivered = false;
    if (status == LUA_OK && lua_type(L, -1) == LUA_TSTRING) {
        const char *reply = lua_tolstring(L, -1, &size);
        delivered = send(receiver, reply, size);
    }
    lua_pop(L, 1);
    return delivered;
}

static int open_chat(lua_State *L)
{
    static const char *const modes[] = {"normal", "preview", "chat", NULL};
    size_t catalog_size, layout_size;
    const char *catalog = luaL_checklstring(L, 1, &catalog_size);
    const char *layout = luaL_checklstring(L, 2, &layout_size);
    luaL_checktype(L, 3, LUA_TFUNCTION);
    const xui_chat_mode mode = (xui_chat_mode)luaL_checkoption(L, 4, "normal", modes);
    lua_chat *chat = lua_newuserdatauv(L, sizeof(*chat), 1);
    *chat = (lua_chat){NULL, L, lua_gettop(L)};
    luaL_setmetatable(L, chat_type);
    lua_pushvalue(L, 3);
    lua_setiuservalue(L, chat->self, 1);
    xui_chat_error error = {0};
    chat->chat = xui_win32_chat_open(catalog, catalog_size, layout, layout_size, settings, chat, mode, &error);
    chat->active = NULL;
    if (!chat->chat) return fail(L, error.message);
    return 1;
}

static lua_chat *get_chat(lua_State *L) { return luaL_checkudata(L, 1, chat_type); }

static int close_chat(lua_State *L)
{
    lua_chat *chat = get_chat(L);
    if (chat->active) return fail(L, "Cannot close a chat during its settings callback");
    xui_win32_chat_destroy(chat->chat);
    chat->chat = NULL;
    lua_pushnil(L);
    lua_setiuservalue(L, 1, 1);
    return 0;
}

static int step(lua_State *L)
{
    lua_chat *chat = get_chat(L);
    if (chat->active) return fail(L, "Cannot step a chat during its settings callback");
    if (!chat->chat) return fail(L, "The xui chat is closed");
    chat->self = 1;
    chat->active = L;
    xui_chat_error error = {0};
    const bool ok = xui_win32_chat_step(chat->chat, &error);
    chat->active = NULL;
    if (!ok) return fail(L, error.message);
    lua_pushboolean(L, true);
    return 1;
}

static int should_close(lua_State *L)
{
    lua_chat *chat = get_chat(L);
    lua_pushboolean(L, !chat->chat || xui_win32_chat_closed(chat->chat));
    return 1;
}

static int test_passed(lua_State *L)
{
    lua_chat *chat = get_chat(L);
    lua_pushboolean(L, chat->chat && xui_win32_chat_test_passed(chat->chat));
    return 1;
}

static int poll_request(lua_State *L)
{
    lua_chat *chat = get_chat(L);
    if (chat->active || !chat->chat) return 0;
    size_t size;
    const char *text = xui_win32_chat_request(chat->chat, &size);
    if (!text) return 0;
    lua_pushlstring(L, text, size);
    xui_win32_chat_clear_request(chat->chat);
    return 1;
}

static int take_cancel(lua_State *L)
{
    lua_chat *chat = get_chat(L);
    lua_pushboolean(L, !chat->active && chat->chat && xui_win32_chat_take_cancel(chat->chat));
    return 1;
}

static int receive(lua_State *L)
{
    lua_chat *chat = get_chat(L);
    size_t size;
    const char *packet = luaL_checklstring(L, 2, &size);
    luaL_checktype(L, 3, LUA_TBOOLEAN);
    if (chat->active) return fail(L, "Cannot update a chat during its settings callback");
    if (!chat->chat) return fail(L, "The xui chat is closed");
    chat->self = 1;
    chat->active = L;
    xui_chat_error error = {0};
    bool accepted;
    const bool ok = xui_win32_chat_receive(chat->chat, packet, size, lua_toboolean(L, 3), &accepted, &error);
    chat->active = NULL;
    if (!ok) return fail(L, error.message);
    lua_pushboolean(L, accepted);
    return 1;
}

static void register_chat(lua_State *L)
{
    static const luaL_Reg methods[] = {
        {"step", step}, {"should_close", should_close}, {"close", close_chat},
        {"poll_request", poll_request}, {"take_cancel", take_cancel}, {"receive", receive},
        {"test_passed", test_passed}, {NULL, NULL},
    };
    if (luaL_newmetatable(L, chat_type)) {
        lua_pushcfunction(L, close_chat);
        lua_setfield(L, -2, "__gc");
        lua_pushcfunction(L, close_chat);
        lua_setfield(L, -2, "__close");
        luaL_newlib(L, methods);
        lua_setfield(L, -2, "__index");
    }
    lua_pop(L, 1);
    lua_pushcfunction(L, open_chat);
    lua_setfield(L, -2, "open_chat");
}

#ifdef XUI_LUA_STATIC
int luaopen_xui_native_chat(lua_State *L)
{
    lua_newtable(L);
    register_chat(L);
    return 1;
}
#endif
