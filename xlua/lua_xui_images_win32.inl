static const char image_pixels_type[] = "xui.win32.image_pixels";

static int close_image_pixels(lua_State *L)
{
    xui_win32_free_image_pixels(lua_touserdata(L, 1));
    return 0;
}

static void register_image_pixels(lua_State *L)
{
    if (luaL_newmetatable(L, image_pixels_type)) {
        lua_pushcfunction(L, close_image_pixels);
        lua_setfield(L, -2, "__close");
    }
    lua_pop(L, 1);
}

static int push_image_data(lua_State *L)
{
    const xui_win32_image_data *image = lua_touserdata(L, 1);
    lua_pushlstring(L, image->data, image->length);
    if (!lua_toboolean(L, 2)) return 1;
    lua_pushstring(L, image->media_type);
    return 2;
}

static int return_image_data(lua_State *L, xui_win32_image_data *image, int results)
{
    // Protect the Lua allocation so the native buffer is freed on error.
    lua_pushcfunction(L, push_image_data);
    lua_pushlightuserdata(L, image);
    lua_pushboolean(L, results == 2);
    const int status = lua_pcall(L, 2, results, 0);
    xui_win32_free_image_data(image);
    return status == LUA_OK ? results : lua_error(L);
}

int _xui_lua_take_image_paste(lua_State *L, xui_window *window, xui_widget_id target)
{
    xui_win32_image_data image = {0};
    const xui_window_result result = xui_window_win32_take_image_paste(window, target, &image);
    if (result == XUI_WINDOW_NO_RESULT) return 0;
    if (result == XUI_WINDOW_ERROR) return fail(L, "Could not read the clipboard image");
    return return_image_data(L, &image, 1);
}

int _xui_lua_image_texture(lua_State *L, int owner, int index)
{
    xui_window *window = *(xui_window **)luaL_checkudata(L, owner, window_type);
    if (xui_window_closed(window)) return fail(L, "The xui window is closed");
    size_t length;
    const char *bytes = luaL_checklstring(L, index, &length);
    if (!length || length > XUI_WIN32_MAX_IMAGE_BYTES) return fail(L, "Invalid encoded image size");
    xui_win32_image_pixels *image = lua_newuserdatauv(L, sizeof(*image), 0);
    *image = (xui_win32_image_pixels){0};
    luaL_setmetatable(L, image_pixels_type);
    lua_toclose(L, -1);
    if (!xui_win32_decode_image(bytes, length, 1024, image))
        return fail(L, "Could not decode the image");
    if (!xui_lua_push_win32_texture(L, window, image->data, image->length, image->width, image->height, image->pitch))
        return fail(L, "Could not upload the image");
    retain_texture_owner(L, owner);
    lua_pushinteger(L, image->width);
    lua_pushinteger(L, image->height);
    return 3;
}

int _xui_lua_read_image_file(lua_State *L)
{
    size_t length;
    const char *path = luaL_checklstring(L, 1, &length);
    if (memchr(path, 0, length)) return 0;
    wchar_t *wide = xui_utf8_to_utf16_alloc(path, length);
    if (!wide) return 0;
    xui_win32_image_data image = {0};
    const bool loaded = xui_win32_read_image_file(wide, &image);
    free(wide);
    return loaded ? return_image_data(L, &image, 2) : 0;
}
