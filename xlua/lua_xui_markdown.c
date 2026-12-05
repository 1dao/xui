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

#include <stdbool.h>
#include <string.h>

typedef struct {
    const char *text;
    size_t length;
} markdown_text;

static bool space(char ch)
{
    return ch == ' ' || (ch >= '\t' && ch <= '\r');
}

static markdown_text slice(markdown_text value, size_t first, size_t last)
{
    return (markdown_text){value.text + first, last - first};
}

static size_t skip_space(markdown_text text, size_t index)
{
    while (index < text.length && space(text.text[index])) ++index;
    return index;
}

static markdown_text trim(markdown_text text)
{
    const size_t first = skip_space(text, 0);
    size_t last = text.length;
    while (last > first && space(text.text[last - 1])) --last;
    return slice(text, first, last);
}

static markdown_text stack_text(lua_State *L, int index)
{
    markdown_text text;
    text.text = lua_tolstring(L, index, &text.length);
    return text;
}

static void push_text(lua_State *L, markdown_text text)
{
    lua_pushlstring(L, text.text, text.length);
}

static void add_text(luaL_Buffer *out, markdown_text text)
{
    if (text.length) luaL_addlstring(out, text.text, text.length);
}

static size_t find_mark(markdown_text text, size_t first, const char *mark, size_t length)
{
    for (; first < text.length && length <= text.length - first; ++first) {
        if (memcmp(text.text + first, mark, length) == 0) return first;
    }
    return text.length;
}

typedef enum { INLINE_LINK, INLINE_STAR, INLINE_UNDERSCORE, INLINE_CODE } inline_kind;

typedef struct {
    size_t after;
    markdown_text body;
} inline_match;

static bool match_link(markdown_text text, size_t first, bool styled, inline_match *match)
{
    size_t bracket = first + 1;
    if (styled) {
        while (bracket < text.length && text.text[bracket] != ']' && text.text[bracket] != '[') ++bracket;
        if (bracket == first + 1 || bracket == text.length || text.text[bracket] != ']') return false;
        if (bracket + 1 == text.length || text.text[bracket + 1] != '(') return false;
    } else {
        bracket = find_mark(text, bracket, "](", 2);
        if (bracket == text.length) return false;
    }
    size_t depth = 1;
    for (size_t i = bracket + 2; i < text.length; ++i) {
        const char ch = text.text[i];
        if (styled && ch == '(') ++depth;
        if (ch == ')' && --depth == 0) {
            *match = (inline_match){i + 1, slice(text, first + 1, bracket)};
            return true;
        }
    }
    return false;
}

static bool match_inline(markdown_text text, size_t first, inline_kind kind, bool styled, inline_match *match)
{
    if (kind == INLINE_LINK) return text.text[first] == '[' && match_link(text, first, styled, match);
    const char *marker = kind == INLINE_STAR ? "**" : kind == INLINE_UNDERSCORE ? "__" : "`";
    const size_t width = kind == INLINE_CODE ? 1 : 2;
    if (width > text.length - first || memcmp(text.text + first, marker, width) != 0) return false;
    const size_t last = find_mark(text, first + width, marker, width);
    if (last == text.length) return false;
    *match = (inline_match){last + width, slice(text, first + width, last)};
    return true;
}

static void push_stripped(lua_State *L, markdown_text text)
{
    // The legacy plain-text API strips the four kinds in this order.
    const int initial = lua_gettop(L);
    for (inline_kind kind = INLINE_LINK; kind <= INLINE_CODE; ++kind) {
        luaL_Buffer out;
        luaL_buffinit(L, &out);
        size_t start = 0;
        for (size_t i = 0; i < text.length;) {
            inline_match match;
            if (match_inline(text, i, kind, false, &match)) {
                add_text(&out, slice(text, start, i));
                add_text(&out, match.body);
                start = i = match.after;
            } else {
                ++i;
            }
        }
        add_text(&out, slice(text, start, text.length));
        luaL_pushresult(&out);
        if (lua_gettop(L) > initial + 1) lua_remove(L, initial + 1);
        text = stack_text(L, -1);
    }
}

static int strip_inline(lua_State *L)
{
    size_t length;
    const char *text = luaL_checklstring(L, 1, &length);
    push_stripped(L, (markdown_text){text, length});
    return 1;
}

typedef struct {
    luaL_Buffer buffer;
    lua_State *lua;
    size_t length;
    int bold, syntax;
    lua_Integer bold_count, syntax_count;
} inline_output;

static void append_inline(inline_output *out, markdown_text text)
{
    add_text(&out->buffer, text);
    out->length += text.length;
}

static void span(inline_output *out, int list, lua_Integer *count, size_t first, const char *kind)
{
    lua_State *L = out->lua;
    lua_createtable(L, 0, kind ? 3 : 2);
    lua_pushinteger(L, (lua_Integer)first + 1);
    lua_setfield(L, -2, "first");
    lua_pushinteger(L, (lua_Integer)out->length);
    lua_setfield(L, -2, "last");
    if (kind) {
        lua_pushstring(L, kind);
        lua_setfield(L, -2, "kind");
    }
    lua_rawseti(L, list, ++*count);
}

static void style_inline(inline_output *out, markdown_text text, unsigned depth)
{
    if (depth == 8) {
        append_inline(out, text);
        return;
    }
    size_t start = 0;
    for (size_t i = 0; i < text.length;) {
        inline_kind kind;
        switch (text.text[i]) {
            case '[': kind = INLINE_LINK; break;
            case '*': kind = INLINE_STAR; break;
            case '_': kind = INLINE_UNDERSCORE; break;
            case '`': kind = INLINE_CODE; break;
            default: ++i; continue;
        }
        inline_match match;
        if (!match_inline(text, i, kind, true, &match)) {
            ++i;
            continue;
        }
        append_inline(out, slice(text, start, i));
        const size_t first = out->length;
        if (kind == INLINE_LINK || kind == INLINE_CODE) {
            append_inline(out, match.body);
            if (out->length > first)
                span(out, out->syntax, &out->syntax_count, first, kind == INLINE_LINK ? "link" : "string");
        } else {
            style_inline(out, match.body, depth + 1);
            span(out, out->bold, &out->bold_count, first, NULL);
        }
        start = i = match.after;
    }
    append_inline(out, slice(text, start, text.length));
}

static int row(lua_State *L, int palette, const char *color)
{
    lua_newtable(L);
    if (palette) {
        lua_getfield(L, palette, color);
        lua_setfield(L, -2, "color");
    }
    return lua_gettop(L);
}

static void set_text(lua_State *L, int field_table, const char *field, markdown_text text)
{
    push_text(L, text);
    lua_setfield(L, field_table, field);
}

static void styled_row(lua_State *L, int palette, const char *color, markdown_text text,
                       markdown_text indent, const char *prefix)
{
    const int result = row(L, palette, color);
    lua_newtable(L);
    lua_newtable(L);
    inline_output out = {.lua = L, .bold = result + 1, .syntax = result + 2};
    luaL_buffinit(L, &out.buffer);
    append_inline(&out, indent);
    if (prefix) append_inline(&out, (markdown_text){prefix, strlen(prefix)});
    style_inline(&out, text, 0);
    luaL_pushresult(&out.buffer);
    lua_setfield(L, result, "text");
    lua_setfield(L, result, "syntax");
    lua_setfield(L, result, "bold_spans");
}

static bool horizontal_rule(markdown_text text)
{
    size_t marks = 0;
    for (size_t i = 0; i < text.length; ++i) {
        const char ch = text.text[i];
        if (ch == '-' || ch == '*' || ch == '_') ++marks;
        else if (!space(ch)) return false;
    }
    return marks >= 3;
}

static bool table_separator(markdown_text cell)
{
    size_t i = 0;
    if (i < cell.length && cell.text[i] == ':') ++i;
    const size_t start = i;
    while (i < cell.length && cell.text[i] == '-') ++i;
    return i > start && (i == cell.length || (i + 1 == cell.length && cell.text[i] == ':'));
}

static void table_cells(lua_State *L, markdown_text body)
{
    if (body.length && body.text[0] == '|') body = slice(body, 1, body.length);
    if (body.length && body.text[body.length - 1] == '|') --body.length;
    const int result = lua_gettop(L);
    lua_newtable(L);
    lua_Integer count = 0;
    bool separator = true;
    size_t start = 0;
    for (size_t i = 0; i <= body.length; ++i) {
        if (i < body.length && (body.text[i] != '|' || (i && body.text[i - 1] == '\\'))) continue;
        markdown_text cell = trim(slice(body, start, i));
        separator = separator && table_separator(cell);
        luaL_Buffer buffer;
        luaL_buffinit(L, &buffer);
        for (size_t j = 0; j < cell.length; ++j) {
            if (cell.text[j] == '\\' && j + 1 < cell.length && cell.text[j + 1] == '|') ++j;
            luaL_addchar(&buffer, cell.text[j]);
        }
        luaL_pushresult(&buffer);
        push_stripped(L, stack_text(L, -1));
        lua_remove(L, -2);
        lua_rawseti(L, result + 1, ++count);
        start = i + 1;
    }
    lua_setfield(L, result, "cells");
    lua_pushboolean(L, separator);
    lua_setfield(L, result, "separator");
}

static void classify(lua_State *L, markdown_text line, int palette, bool loose)
{
    if (!line.length) {
        set_text(L, row(L, palette, "text"), "text", line);
        return;
    }
    size_t hashes = 0;
    while (hashes < line.length && line.text[hashes] == '#') ++hashes;
    if (hashes && hashes < line.length && space(line.text[hashes])) {
        styled_row(L, palette, "heading", slice(line, skip_space(line, hashes), line.length),
            (markdown_text){0}, NULL);
        lua_pushboolean(L, true);
        lua_setfield(L, -2, "bold");
        lua_pushinteger(L, hashes < 6 ? (lua_Integer)hashes : 6);
        lua_setfield(L, -2, "heading_level");
        return;
    }
    if (horizontal_rule(line)) {
        const int result = row(L, palette, "hr");
        lua_pushliteral(L, "");
        lua_setfield(L, result, "text");
        lua_pushboolean(L, true);
        lua_setfield(L, result, "hr");
        return;
    }
    const size_t first = skip_space(line, 0);
    if (first < line.length) {
        const char marker = line.text[first];
        if (marker == '>') {
            size_t start = first + 1;
            if (start < line.length && space(line.text[start])) ++start;
            styled_row(L, palette, "quote", slice(line, start, line.length), (markdown_text){0}, "┃ ");
            return;
        }
        if ((marker == '-' || marker == '*' || marker == '+') && first + 1 < line.length &&
                space(line.text[first + 1])) {
            styled_row(L, palette, "bullet", slice(line, skip_space(line, first + 1), line.length),
                slice(line, 0, first), "• ");
            return;
        }
        size_t digit = first;
        while (digit < line.length && line.text[digit] >= '0' && line.text[digit] <= '9') ++digit;
        if (digit > first && digit + 1 < line.length && (line.text[digit] == '.' || line.text[digit] == ')') &&
                space(line.text[digit + 1])) {
            styled_row(L, palette, "bullet", slice(line, skip_space(line, digit + 1), line.length),
                slice(line, 0, digit + 1), " ");
            return;
        }
    }
    const markdown_text body = trim(line);
    const bool table = (body.length >= 2 && body.text[0] == '|' && body.text[body.length - 1] == '|') ||
        (loose && memchr(body.text, '|', body.length));
    if (table && !loose) set_text(L, row(L, palette, "table"), "text", line);
    else styled_row(L, palette, "text", line, (markdown_text){0}, NULL);
    if (table) table_cells(L, body);
}

static markdown_text fence_run(markdown_text line, markdown_text *info)
{
    const size_t first = skip_space(line, 0);
    if (first == line.length || (line.text[first] != '`' && line.text[first] != '~')) return (markdown_text){0};
    size_t after = first + 1;
    while (after < line.length && line.text[after] == line.text[first]) ++after;
    if (after - first < 3) return (markdown_text){0};
    *info = slice(line, skip_space(line, after), line.length);
    return slice(line, first, after);
}

static void join_lines(lua_State *L, int lines)
{
    luaL_Buffer out;
    luaL_buffinit(L, &out);
    const lua_Integer count = (lua_Integer)lua_rawlen(L, lines);
    for (lua_Integer i = 1; i <= count; ++i) {
        if (i > 1) luaL_addchar(&out, '\n');
        lua_rawgeti(L, lines, i);
        luaL_addvalue(&out);
    }
    luaL_pushresult(&out);
}

static void finish_fence(lua_State *L, int rows, lua_Integer index)
{
    const int lines = lua_gettop(L);
    lua_rawgeti(L, rows, index);
    join_lines(L, lines);
    lua_setfield(L, -2, "text");
    lua_pop(L, 2);
}

static markdown_text input_text(lua_State *L, int index)
{
    if (lua_toboolean(L, index)) {
        size_t length;
        const char *text = luaL_tolstring(L, index, &length);
        return (markdown_text){text, length};
    }
    return (markdown_text){"", 0};
}

static void parse_rows(lua_State *L, markdown_text text, int palette, bool loose)
{
    lua_newtable(L);
    const int rows = lua_gettop(L);
    lua_Integer count = 0, code_lines = 0;
    markdown_text opening = {0};
    for (size_t start = 0; start < text.length;) {
        const size_t newline = find_mark(text, start, "\n", 1);
        markdown_text line = slice(text, start, newline);
        if (line.length && line.text[line.length - 1] == '\r') --line.length;
        if (newline == text.length && !line.length) break;
        start = newline < text.length ? newline + 1 : newline;
        markdown_text info = {0};
        const markdown_text fence = fence_run(line, &info);
        if (opening.length) {
            if (fence.length >= opening.length && fence.text[0] == opening.text[0] && !info.length) {
                finish_fence(L, rows, count);
                opening = (markdown_text){0};
            } else {
                push_text(L, line);
                lua_rawseti(L, rows + 1, ++code_lines);
            }
        } else if (fence.length) {
            opening = fence;
            code_lines = 0;
            lua_newtable(L);
            const int result = lua_gettop(L);
            lua_newtable(L);
            const int code = lua_gettop(L);
            set_text(L, code, "fence", fence);
            set_text(L, code, "language", info);
            lua_newtable(L);
            lua_pushvalue(L, -1);
            lua_setfield(L, code, "lines");
            lua_insert(L, code);
            lua_setfield(L, result, "code");
            lua_insert(L, result);
            lua_rawseti(L, rows, ++count);
        } else {
            classify(L, line, palette, loose);
            lua_rawseti(L, rows, ++count);
        }
    }
    if (opening.length) finish_fence(L, rows, count);
}

static int parse(lua_State *L)
{
    const int palette = lua_toboolean(L, 2) ? 2 : 0;
    if (palette) luaL_checktype(L, palette, LUA_TTABLE);
    const bool loose = lua_isnoneornil(L, 3) || lua_toboolean(L, 3);
    parse_rows(L, input_text(L, 1), palette, loose);
    return 1;
}

static lua_Integer cell_count(lua_State *L, int block)
{
    lua_getfield(L, block, "cells");
    const lua_Integer count = (lua_Integer)lua_rawlen(L, -1);
    lua_pop(L, 1);
    return count;
}

static bool flag(lua_State *L, int block, const char *key)
{
    lua_getfield(L, block, key);
    const bool enabled = lua_toboolean(L, -1);
    lua_pop(L, 1);
    return enabled;
}

static void rich_span(lua_State *L, lua_Integer first, lua_Integer last)
{
    lua_createtable(L, 2, 0);
    lua_pushinteger(L, first);
    lua_rawseti(L, -2, 1);
    lua_pushinteger(L, last);
    lua_rawseti(L, -2, 2);
}

static void rich_table(lua_State *L, int block, int result, lua_Integer columns, bool header, bool header_known)
{
    lua_getfield(L, block, "cells");
    const int cells = lua_gettop(L);
    luaL_Buffer label;
    luaL_buffinit(L, &label);
    for (lua_Integer i = 1; i <= columns; ++i) {
        if (i > 1) luaL_addchar(&label, '\t');
        if (lua_rawgeti(L, cells, i) == LUA_TSTRING) {
            markdown_text text = stack_text(L, -1);
            // The cells table still owns the string. Leave the buffer on top.
            lua_pop(L, 1);
            for (size_t j = 0; j < text.length; ++j)
                luaL_addchar(&label, text.text[j] == '\t' ? ' ' : text.text[j]);
        } else {
            lua_pop(L, 1);
        }
    }
    luaL_pushresult(&label);
    const lua_Integer size = (lua_Integer)lua_rawlen(L, -1);
    lua_setfield(L, result, "label");
    lua_pop(L, 1);
    lua_pushliteral(L, "paragraph");
    lua_setfield(L, result, "kind");
    lua_pushinteger(L, columns);
    lua_setfield(L, result, "table_columns");
    if (header_known) {
        lua_pushboolean(L, header);
        lua_setfield(L, result, "table_header");
    }
    if (header && size > 0) {
        lua_createtable(L, 1, 0);
        rich_span(L, 0, size);
        lua_rawseti(L, -2, 1);
        lua_setfield(L, result, "bold");
    }
}

static void rich_bold(lua_State *L, int block, int result)
{
    lua_getfield(L, block, "bold_spans");
    const int spans = lua_gettop(L);
    const lua_Integer count = (lua_Integer)lua_rawlen(L, spans);
    lua_newtable(L);
    const int bold = lua_gettop(L);
    lua_Integer used = 0;
    for (lua_Integer i = 1; i <= count; ++i) {
        lua_rawgeti(L, spans, i);
        lua_getfield(L, -1, "first");
        lua_getfield(L, -2, "last");
        const lua_Integer first = lua_tointeger(L, -2), last = lua_tointeger(L, -1);
        lua_pop(L, 3);
        if (last >= first) {
            rich_span(L, first - 1, last);
            lua_rawseti(L, bold, ++used);
        }
    }
    if (used) lua_setfield(L, result, "bold");
    else lua_pop(L, 1);
    lua_pop(L, 1);
}

static void rich_block(lua_State *L, int block, int result, bool highlight)
{
    lua_getfield(L, block, "text");
    lua_setfield(L, result, "label");
    lua_getfield(L, block, "heading_level");
    lua_setfield(L, result, "heading");
    const bool code = lua_getfield(L, block, "code") == LUA_TTABLE;
    const int code_table = lua_gettop(L);
    lua_pushstring(L, code ? "code" : flag(L, block, "bold") ? "heading" :
        flag(L, block, "hr") ? "rule" : "paragraph");
    lua_setfield(L, result, "kind");
    if (code) {
        lua_getfield(L, code_table, "language");
        const markdown_text info = stack_text(L, -1);
        const size_t first = skip_space(info, 0);
        size_t last = first;
        while (last < info.length && !space(info.text[last])) ++last;
        set_text(L, result, "language", slice(info, first, last));
        lua_pop(L, 1);
    }
    if (code && highlight) {
        lua_pushvalue(L, 2);
        lua_getfield(L, block, "text");
        lua_getfield(L, code_table, "language");
        lua_call(L, 2, 1);
    } else {
        lua_pushnil(L);
    }
    if (!lua_toboolean(L, -1)) {
        lua_pop(L, 1);
        lua_getfield(L, block, "syntax");
    }
    lua_setfield(L, result, "syntax");
    lua_pop(L, 1);
    rich_bold(L, block, result);
}

static int rich_rows(lua_State *L)
{
    const bool highlight = lua_toboolean(L, 2);
    if (highlight) luaL_checktype(L, 2, LUA_TFUNCTION);
    parse_rows(L, input_text(L, 1), 0, true);
    const int blocks = lua_gettop(L);
    lua_newtable(L);
    const int rows = lua_gettop(L);
    const lua_Integer count = (lua_Integer)lua_rawlen(L, blocks);
    lua_Integer columns = 0, separator_index = 0, used = 0;
    for (lua_Integer i = 1; i <= count; ++i) {
        lua_rawgeti(L, blocks, i);
        const int block = lua_gettop(L);
        const lua_Integer cells = cell_count(L, block);
        const bool separator = flag(L, block, "separator");
        bool header = false, header_known = true;
        if (cells > 0 && cells <= 128 && !separator) {
            header_known = false;
            if (i < count) {
                lua_rawgeti(L, blocks, i + 1);
                const int next = lua_gettop(L);
                header_known = lua_getfield(L, next, "separator") != LUA_TNIL;
                header = lua_toboolean(L, -1) && cell_count(L, next) == cells;
                lua_pop(L, 2);
            }
        }
        if (header) {
            columns = cells;
            separator_index = i + 1;
        }
        if (i != separator_index) {
            lua_newtable(L);
            const int result = lua_gettop(L);
            if (columns && cells && !separator) {
                rich_table(L, block, result, columns, header, header_known);
            } else {
                columns = 0;
                rich_block(L, block, result, highlight);
            }
            lua_pushfstring(L, "%I", ++used);
            lua_setfield(L, result, "id");
            lua_rawseti(L, rows, used);
        }
        lua_pop(L, 1);
    }
    return 1;
}

int xui_lua_open_markdown(lua_State *L)
{
    static const luaL_Reg methods[] = {
        {"parse", parse}, {"rich_rows", rich_rows}, {"strip_inline", strip_inline}, {NULL, NULL},
    };
    luaL_newlib(L, methods);
    return 1;
}
