#if defined(XUI_USE_SYSTEM_LUA)
#include "lua.h"
#include "lauxlib.h"
#else
#if defined(_WIN32) && !defined(XUI_LUA_STATIC)
#define LUA_BUILD_AS_DLL
#endif
#include "minilua.h"
#endif

#include "lua_xui_markdown.h"
#include "../markdown_internal.h"

#include <stdlib.h>

static const char storage_type[] = "xui.markdown.storage";

typedef struct {
    xui_markdown_document *document;
    char *text;
} markdown_storage;

static int close_storage(lua_State *L)
{
    markdown_storage *storage = lua_touserdata(L, 1);
    xui_markdown_free(storage->document);
    free(storage->text);
    return 0;
}

static markdown_storage *new_storage(lua_State *L)
{
    markdown_storage *storage = lua_newuserdatauv(L, sizeof(*storage), 0);
    *storage = (markdown_storage){0};
    luaL_setmetatable(L, storage_type);
    lua_toclose(L, -1);
    return storage;
}

static void push_text(lua_State *L, xui_markdown_text text)
{
    lua_pushlstring(L, text.text ? text.text : "", text.length);
}

static void set_text(lua_State *L, int table, const char *field, xui_markdown_text text)
{
    push_text(L, text);
    lua_setfield(L, table, field);
}

static xui_markdown_text input_text(lua_State *L, int index)
{
    if (!lua_toboolean(L, index)) return (xui_markdown_text){"", 0};
    size_t length;
    const char *text = luaL_tolstring(L, index, &length);
    return (xui_markdown_text){text, length};
}

static int strip_inline(lua_State *L)
{
    size_t length;
    const char *text = luaL_checklstring(L, 1, &length);
    markdown_storage *storage = new_storage(L);
    size_t size;
    storage->text = _xui_markdown_strip(text, length, &size);
    if (!storage->text) return luaL_error(L, "Could not strip Markdown");
    lua_pushlstring(L, storage->text, size);
    return 1;
}

static void push_text_list(lua_State *L, const xui_markdown_text *items, size_t count)
{
    lua_newtable(L);
    for (size_t i = 0; i < count; ++i) {
        push_text(L, items[i]);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
}

static void push_named_spans(lua_State *L, const xui_markdown_span *spans, size_t count, bool bold)
{
    lua_newtable(L);
    lua_Integer used = 0;
    for (size_t i = 0; i < count; ++i) {
        const xui_markdown_span *span = &spans[i];
        if (bold != (span->kind == XUI_MARKDOWN_BOLD)) continue;
        lua_createtable(L, 0, bold ? 2 : 3);
        lua_pushinteger(L, (lua_Integer)span->start + 1);
        lua_setfield(L, -2, "first");
        lua_pushinteger(L, (lua_Integer)span->end);
        lua_setfield(L, -2, "last");
        if (!bold) {
            lua_pushstring(L, span->kind == XUI_MARKDOWN_LINK ? "link" : "string");
            lua_setfield(L, -2, "kind");
        }
        lua_rawseti(L, -2, ++used);
    }
}

static void push_block(lua_State *L, const _xui_markdown_block *block, int palette)
{
    static const char *const roles[] = {"text", "heading", "bullet", "quote", "hr", "table"};
    lua_newtable(L);
    const int out = lua_gettop(L);
    set_text(L, out, "text", block->text);
    if (block->role == _XUI_MD_CODE) {
        lua_newtable(L);
        const int code = lua_gettop(L);
        set_text(L, code, "language", block->info);
        set_text(L, code, "fence", block->fence);
        push_text_list(L, block->lines, block->line_count);
        lua_setfield(L, code, "lines");
        lua_setfield(L, out, "code");
        return;
    }
    if (palette) {
        const _xui_markdown_role role = block->role == _XUI_MD_TABLE && block->styled ? _XUI_MD_TEXT : block->role;
        lua_getfield(L, palette, roles[role]);
        lua_setfield(L, out, "color");
    }
    if (block->heading) {
        lua_pushboolean(L, true);
        lua_setfield(L, out, "bold");
        lua_pushinteger(L, block->heading);
        lua_setfield(L, out, "heading_level");
    }
    if (block->role == _XUI_MD_RULE) {
        lua_pushboolean(L, true);
        lua_setfield(L, out, "hr");
    }
    if (block->styled) {
        push_named_spans(L, block->spans, block->span_count, true);
        lua_setfield(L, out, "bold_spans");
        push_named_spans(L, block->spans, block->span_count, false);
        lua_setfield(L, out, "syntax");
    }
    if (block->cell_count) {
        push_text_list(L, block->cells, block->cell_count);
        lua_setfield(L, out, "cells");
        lua_pushboolean(L, block->separator);
        lua_setfield(L, out, "separator");
    }
}

static int parse(lua_State *L)
{
    const int palette = lua_toboolean(L, 2) ? 2 : 0;
    if (palette) luaL_checktype(L, palette, LUA_TTABLE);
    const bool loose = lua_isnoneornil(L, 3) || lua_toboolean(L, 3);
    const xui_markdown_text text = input_text(L, 1);
    markdown_storage *storage = new_storage(L);
    xui_markdown_document *document = _xui_markdown_parse(text.text, text.length, loose);
    if (!document) return luaL_error(L, "Could not parse Markdown");
    storage->document = document;
    lua_newtable(L);
    for (size_t i = 0; i < document->block_count; ++i) {
        push_block(L, &document->blocks[i], palette);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    return 1;
}

static void set_bold(lua_State *L, int out, const xui_markdown_row *row)
{
    lua_Integer count = 0;
    for (size_t i = 0; i < row->span_count; ++i) {
        const xui_markdown_span *span = &row->spans[i];
        if (span->kind != XUI_MARKDOWN_BOLD) continue;
        if (!count) lua_newtable(L);
        lua_createtable(L, 2, 0);
        lua_pushinteger(L, (lua_Integer)span->start);
        lua_rawseti(L, -2, 1);
        lua_pushinteger(L, (lua_Integer)span->end);
        lua_rawseti(L, -2, 2);
        lua_rawseti(L, -2, ++count);
    }
    if (count) lua_setfield(L, out, "bold");
}

static void push_rich_row(lua_State *L, const _xui_markdown_rich_row *entry, size_t index, bool highlight)
{
    static const char *const kinds[] = {"paragraph", "heading", "rule", "code"};
    const xui_markdown_row *row = &entry->row;
    lua_newtable(L);
    const int out = lua_gettop(L);
    set_text(L, out, "label", row->text);
    lua_pushfstring(L, "%I", (lua_Integer)index + 1);
    lua_setfield(L, out, "id");
    lua_pushstring(L, kinds[row->kind]);
    lua_setfield(L, out, "kind");
    if (row->heading_level) {
        lua_pushinteger(L, row->heading_level);
        lua_setfield(L, out, "heading");
    }
    if (row->table_columns) {
        lua_pushinteger(L, row->table_columns);
        lua_setfield(L, out, "table_columns");
        if (entry->header_present) {
            lua_pushboolean(L, row->table_header);
            lua_setfield(L, out, "table_header");
        }
    }
    if (row->kind == XUI_MARKDOWN_CODE) {
        set_text(L, out, "language", row->language);
        if (highlight) {
            lua_pushvalue(L, 2);
            push_text(L, row->text);
            push_text(L, row->info);
            lua_call(L, 2, 1);
            if (lua_toboolean(L, -1)) lua_setfield(L, out, "syntax");
            else lua_pop(L, 1);
        }
    } else if (entry->styled) {
        push_named_spans(L, row->spans, row->span_count, false);
        lua_setfield(L, out, "syntax");
    }
    set_bold(L, out, row);
}

static int rich_rows(lua_State *L)
{
    const bool highlight = lua_toboolean(L, 2);
    if (highlight) luaL_checktype(L, 2, LUA_TFUNCTION);
    const xui_markdown_text text = input_text(L, 1);
    markdown_storage *storage = new_storage(L);
    xui_markdown_document *document = xui_markdown_compile(text.text, text.length);
    if (!document) return luaL_error(L, "Could not compile Markdown");
    storage->document = document;
    lua_newtable(L);
    for (size_t i = 0; i < xui_markdown_row_count(document); ++i) {
        push_rich_row(L, &document->rows[i], i, highlight);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    return 1;
}

int xui_lua_open_markdown(lua_State *L)
{
    if (luaL_newmetatable(L, storage_type)) {
        lua_pushcfunction(L, close_storage);
        lua_setfield(L, -2, "__close");
    }
    lua_pop(L, 1);
    static const luaL_Reg methods[] = {
        {"parse", parse}, {"rich_rows", rich_rows}, {"strip_inline", strip_inline}, {NULL, NULL},
    };
    luaL_newlib(L, methods);
    return 1;
}
