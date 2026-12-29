static const char json_storage_type[] = "xui.json.storage";
static const char json_array_type[] = "xui.json.array";
static const char json_uint_type[] = "xui.json.uint";
static char json_null_token;

typedef struct {
    json_doc *document;
    char *bytes;
#ifdef _WIN32
    wchar_t *path;
#endif
} lua_json_storage;

static int close_json_storage(lua_State *L)
{
    lua_json_storage *storage = lua_touserdata(L, 1);
    json_doc_free(storage->document);
    free(storage->bytes);
#ifdef _WIN32
    free(storage->path);
#endif
    return 0;
}

static lua_json_storage *new_json_storage(lua_State *L)
{
    lua_json_storage *storage = lua_newuserdatauv(L, sizeof(*storage), 0);
    *storage = (lua_json_storage){0};
    luaL_setmetatable(L, json_storage_type);
    lua_toclose(L, -1);
    return storage;
}

static int json_uint_string(lua_State *L)
{
    const uint64_t *number = luaL_checkudata(L, 1, json_uint_type);
    char digits[21];
    const int length = snprintf(digits, sizeof(digits), "%" PRIu64, *number);
    lua_pushlstring(L, digits, (size_t)length);
    return 1;
}

static void push_json_value(lua_State *L, json_val *value)
{
    luaL_checkstack(L, 4, "JSON nesting");
    switch (value->type) {
        case JSON_NULL:
            lua_pushlightuserdata(L, &json_null_token);
            break;
        case JSON_FALSE:
        case JSON_TRUE:
            lua_pushboolean(L, value->type == JSON_TRUE);
            break;
        case JSON_NUMBER:
            if (value->is_uinteger && value->as.uinteger > (uint64_t)LUA_MAXINTEGER) {
                uint64_t *number = lua_newuserdatauv(L, sizeof(*number), 0);
                *number = value->as.uinteger;
                luaL_setmetatable(L, json_uint_type);
            } else if (value->is_uinteger) {
                lua_pushinteger(L, (lua_Integer)value->as.uinteger);
            } else if (value->is_sinteger && value->as.sinteger >= LUA_MININTEGER) {
                lua_pushinteger(L, (lua_Integer)value->as.sinteger);
            } else {
                lua_pushnumber(L, (lua_Number)json_get_num(value));
            }
            break;
        case JSON_STRING:
            lua_pushlstring(L, value->as.string.ptr, value->as.string.len);
            break;
        case JSON_ARRAY:
            lua_newtable(L);
            luaL_setmetatable(L, json_array_type);
            for (size_t i = 0; i < value->as.array.count; ++i) {
                push_json_value(L, &value->as.array.items[i]);
                lua_rawseti(L, -2, (lua_Integer)i + 1);
            }
            break;
        case JSON_OBJECT:
            lua_newtable(L);
            for (size_t i = 0; i < value->as.object.count; ++i) {
                const json_member *member = &value->as.object.members[i];
                lua_pushlstring(L, member->key->as.string.ptr, member->key->as.string.len);
                push_json_value(L, member->value);
                lua_rawset(L, -3);
            }
            break;
    }
}

static int lua_json_decode(lua_State *L)
{
    size_t length;
    const char *text = luaL_checklstring(L, 1, &length);
    lua_json_storage *storage = new_json_storage(L);
    json_read_err error;
    storage->document = json_read(text, length, &error);
    if (!storage->document) {
        lua_pushnil(L);
        lua_pushfstring(L, "Invalid JSON at byte %I: %s", (lua_Integer)error.pos + 1, error.msg);
        return 2;
    }
    push_json_value(L, json_doc_get_root(storage->document));
    return 1;
}

static bool is_json_array(lua_State *L, int index)
{
    if (!lua_getmetatable(L, index)) return false;
    luaL_getmetatable(L, json_array_type);
    const bool marked = lua_rawequal(L, -2, -1);
    lua_pop(L, 2);
    return marked;
}

static int lua_json_array(lua_State *L)
{
    if (lua_isnoneornil(L, 1)) lua_newtable(L);
    else {
        luaL_checktype(L, 1, LUA_TTABLE);
        if (lua_getmetatable(L, 1)) {
            lua_pop(L, 1);
            luaL_argcheck(L, is_json_array(L, 1), 1, "expected a plain array table");
        }
        lua_pushvalue(L, 1);
    }
    luaL_setmetatable(L, json_array_type);
    return 1;
}

typedef struct {
    lua_State *lua;
    int keep, visiting;
} lua_json_encoder;

static void keep_json_value(lua_json_encoder *encoder)
{
    lua_State *L = encoder->lua;
    lua_rawseti(L, encoder->keep, (lua_Integer)lua_rawlen(L, encoder->keep) + 1);
}

static void *new_json_nodes(lua_json_encoder *encoder, size_t count, size_t item_size)
{
    if (!count) return NULL;
    void *nodes = lua_newuserdatauv(encoder->lua, count * item_size, 0);
    memset(nodes, 0, count * item_size);
    keep_json_value(encoder);
    return nodes;
}

static const char *read_json_value(lua_json_encoder *encoder, int index, json_val *value, unsigned depth);

static const char *read_json_table(lua_json_encoder *encoder, int index, json_val *value, unsigned depth)
{
    lua_State *L = encoder->lua;
    if (depth >= XUI_JSON_MAX_DEPTH) return "JSON nesting limit exceeded";
    lua_pushvalue(L, index);
    lua_rawget(L, encoder->visiting);
    const bool cyclic = lua_toboolean(L, -1);
    lua_pop(L, 1);
    if (cyclic) return "Cannot encode a cyclic JSON table";
    lua_pushvalue(L, index);
    lua_pushboolean(L, true);
    lua_rawset(L, encoder->visiting);

    size_t count = 0;
    lua_Unsigned largest = 0;
    bool indexed = false, named = false;
    lua_pushnil(L);
    while (lua_next(L, index)) {
        if (lua_type(L, -2) == LUA_TSTRING) named = true;
        else if (lua_isinteger(L, -2) && lua_tointeger(L, -2) > 0) {
            const lua_Unsigned key = (lua_Unsigned)lua_tointeger(L, -2);
            if (key > largest) largest = key;
            indexed = true;
        } else return "JSON keys must be strings or positive integer array indexes";
        ++count;
        lua_pop(L, 1);
    }
    const bool array = indexed || is_json_array(L, index);
    if (array && (named || largest != count)) return "JSON arrays require consecutive integer indexes starting at 1";
    if (count > SIZE_MAX / (2 * sizeof(json_val))) return "JSON table is too large";
    json_val *items = new_json_nodes(encoder, array ? count : count * 2, sizeof(*items));
    if (array) {
        value->type = JSON_ARRAY;
        value->as.array.items = items;
        value->as.array.count = count;
        for (size_t i = 0; i < count; ++i) {
            lua_rawgeti(L, index, (lua_Integer)i + 1);
            if (lua_isnil(L, -1)) return "JSON array changed during encoding";
            const char *error = read_json_value(encoder, -1, &items[i], depth + 1);
            if (error) return error;
            lua_pop(L, 1);
        }
    } else {
        json_member *members = new_json_nodes(encoder, count, sizeof(*members));
        value->type = JSON_OBJECT;
        value->as.object.members = members;
        value->as.object.count = count;
        size_t i = 0;
        lua_pushnil(L);
        while (lua_next(L, index)) {
            if (i >= count || lua_type(L, -2) != LUA_TSTRING) return "JSON object changed during encoding";
            json_val *key = &items[2 * i], *item = key + 1;
            members[i++] = (json_member){key, item};
            const char *error = read_json_value(encoder, -2, key, depth + 1);
            if (!error) error = read_json_value(encoder, -1, item, depth + 1);
            if (error) return error;
            lua_pop(L, 1);
        }
        if (i != count) return "JSON object changed during encoding";
    }
    lua_pushvalue(L, index);
    lua_pushnil(L);
    lua_rawset(L, encoder->visiting);
    return NULL;
}

static const char *read_json_value(lua_json_encoder *encoder, int index, json_val *value, unsigned depth)
{
    lua_State *L = encoder->lua;
    luaL_checkstack(L, 8, "JSON nesting");
    index = lua_absindex(L, index);
    switch (lua_type(L, index)) {
        case LUA_TNIL:
            value->type = JSON_NULL;
            return NULL;
        case LUA_TBOOLEAN:
            value->type = lua_toboolean(L, index) ? JSON_TRUE : JSON_FALSE;
            return NULL;
        case LUA_TNUMBER:
            value->type = JSON_NUMBER;
            if (lua_isinteger(L, index)) {
                const lua_Integer number = lua_tointeger(L, index);
                if (number < 0) {
                    value->is_sinteger = true;
                    value->as.sinteger = (int64_t)number;
                } else {
                    value->is_uinteger = true;
                    value->as.uinteger = (uint64_t)number;
                }
            } else {
                value->as.number = (double)lua_tonumber(L, index);
                if (!isfinite(value->as.number)) return "JSON numbers must be finite";
            }
            return NULL;
        case LUA_TSTRING:
            value->type = JSON_STRING;
            value->as.string.ptr = lua_tolstring(L, index, &value->as.string.len);
            lua_pushvalue(L, index);
            keep_json_value(encoder);
            return NULL;
        case LUA_TTABLE:
            return read_json_table(encoder, index, value, depth);
        case LUA_TLIGHTUSERDATA:
            if (lua_touserdata(L, index) == &json_null_token) {
                value->type = JSON_NULL;
                return NULL;
            }
            break;
        case LUA_TUSERDATA: {
            const uint64_t *number = luaL_testudata(L, index, json_uint_type);
            if (number) {
                value->type = JSON_NUMBER;
                value->is_uinteger = true;
                value->as.uinteger = *number;
                return NULL;
            }
            break;
        }
    }
    return "Unsupported Lua value in JSON";
}

static const char *encode_json(lua_State *L, int index, bool pretty, char **bytes, size_t *length)
{
    lua_newtable(L);
    lua_newtable(L);
    lua_json_encoder encoder = {L, lua_gettop(L) - 1, lua_gettop(L)};
    json_val root = {0};
    const char *error = read_json_value(&encoder, index, &root, 0);
    if (error) return error;
    *bytes = pretty ? json_write_pretty(&root, length) : json_write(&root, length);
    return *bytes ? NULL : "Could not encode JSON (invalid UTF-8 or allocation failure)";
}

static int lua_json_encode(lua_State *L)
{
    luaL_checkany(L, 1);
    if (!lua_isnoneornil(L, 2)) luaL_checktype(L, 2, LUA_TBOOLEAN);
    const bool pretty = lua_toboolean(L, 2);
    lua_json_storage *storage = new_json_storage(L);
    size_t length;
    const char *error = encode_json(L, 1, pretty, &storage->bytes, &length);
    if (error) return fail(L, error);
    lua_pushlstring(L, storage->bytes, length);
    return 1;
}

static const xui_path_char *json_layout_path(lua_json_storage *storage, const char *path)
{
#ifdef _WIN32
    storage->path = xui_utf8_to_utf16_alloc(path, strlen(path));
    return storage->path;
#else
    (void)storage;
    return path;
#endif
}

static void ignore_layout_event(void *context, const xui_layout_event *event)
{
    (void)context;
    (void)event;
}

static bool validate_layout_document(const char *bytes, size_t length, xui_layout_error *error)
{
    xui_ui *ui = xui_create((xui_color){0});
    if (!ui) {
        snprintf(error->message, sizeof(error->message), "Could not allocate the layout validator");
        return false;
    }
    const xui_layout_events events = {.emit = ignore_layout_event};
    xui_layout *layout = xui_layout_load_events(ui, XUI_ROOT, bytes, length, &events, error);
    const bool valid = layout != NULL;
    xui_layout_free(layout);
    xui_destroy(ui);
    return valid;
}

static int lua_read_layout_file(lua_State *L)
{
    const char *name = c_string(L, 1);
    lua_json_storage *storage = new_json_storage(L);
    const xui_path_char *path = json_layout_path(storage, name);
    if (!path) return fail(L, "Invalid layout path");
    size_t length;
    const xui_file_result result = xui_read_file(path, XUI_LAYOUT_MAX_BYTES, &storage->bytes, &length);
    if (result == XUI_FILE_TOO_LARGE) return fail(L, "Layout exceeds 1 MiB");
    if (result != XUI_FILE_OK) return fail(L, "Could not read the layout file");
    json_read_err error;
    storage->document = json_read(storage->bytes, length, &error);
    if (!storage->document) return fail(L, error.msg);
    json_val *root = json_doc_get_root(storage->document);
    if (!json_is_obj(root)) return fail(L, "Expected a JSON object for the layout");
    push_json_value(L, root);
    return 1;
}

static int lua_layout_metadata(lua_State *L)
{
    const bool write = lua_gettop(L) >= 3;
    const char *name = c_string(L, 1), *key = c_string(L, 2);
    lua_json_storage *storage = new_json_storage(L);
    const xui_path_char *path = json_layout_path(storage, name);
    if (!path || !*key) return fail(L, "Invalid layout path or metadata key");
    storage->document = xui_layout_read_document(path);
    json_val *root = json_doc_get_root(storage->document);
    if (!json_is_obj(root)) return fail(L, "Invalid layout document");
    if (!write) {
        json_val *value = xui_layout_metadata(root, key);
        if (value) push_json_value(L, value);
        else lua_pushnil(L);
        return 1;
    }
    size_t length;
    const char *error = encode_json(L, 3, false, &storage->bytes, &length);
    if (error) return fail(L, error);
    if (length > XUI_LAYOUT_MAX_BYTES) return fail(L, "Metadata exceeds 1 MiB");
    json_doc *doc = json_read(storage->bytes, length, NULL);
    bool ok = doc && xui_layout_write_metadata(path, root, key, json_doc_get_root(doc));
    json_doc_free(doc);
    if (!ok) return fail(L, "Could not save layout metadata");
    lua_pushboolean(L, true);
    return 1;
}

static int lua_save_layout_file(lua_State *L)
{
    const char *name = c_string(L, 1);
    const bool raw = lua_type(L, 2) == LUA_TSTRING;
    if (!raw) luaL_checktype(L, 2, LUA_TTABLE);
    if (!lua_isnoneornil(L, 3)) luaL_checktype(L, 3, LUA_TBOOLEAN);
    const bool pretty = lua_isnoneornil(L, 3) || lua_toboolean(L, 3);
    lua_json_storage *storage = new_json_storage(L);
    const xui_path_char *path = json_layout_path(storage, name);
    if (!path) return fail(L, "Invalid layout path");
    size_t length;
    const char *bytes;
    if (raw) {
        bytes = lua_tolstring(L, 2, &length);
    } else {
        const char *error = encode_json(L, 2, pretty, &storage->bytes, &length);
        if (error) return fail(L, error);
        bytes = storage->bytes;
    }
    if (length > XUI_LAYOUT_MAX_BYTES) return fail(L, "Layout exceeds 1 MiB");
    xui_layout_error error;
    if (!validate_layout_document(bytes, length, &error)) return fail(L, error.message);
    if (!xui_write_file_atomic(path, bytes, length)) return fail(L, "Could not save the layout file");
    lua_pushboolean(L, true);
    return 1;
}

static void register_json_types(lua_State *L)
{
    if (luaL_newmetatable(L, json_storage_type)) {
        lua_pushcfunction(L, close_json_storage);
        lua_setfield(L, -2, "__close");
    }
    lua_pop(L, 1);
    if (luaL_newmetatable(L, json_uint_type)) {
        lua_pushcfunction(L, json_uint_string);
        lua_setfield(L, -2, "__tostring");
    }
    lua_pop(L, 1);
    luaL_newmetatable(L, json_array_type);
    lua_pop(L, 1);
}
