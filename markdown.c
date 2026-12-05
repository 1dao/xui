#include "markdown_internal.h"

#include <stdlib.h>
#include <string.h>

typedef xui_markdown_text markdown_text;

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


typedef struct {
    char *data;
    size_t size, capacity;
} text_buffer;

static void *grow_storage(void *pointer, size_t *capacity, size_t needed, size_t item_size)
{
    if (needed <= *capacity) return pointer;
    if (needed > SIZE_MAX / item_size) return NULL;
    size_t next = *capacity ? *capacity : 8;
    if (next > SIZE_MAX / item_size / 2) next = needed;
    else next *= 2;
    if (next < needed) next = needed;
    void *allocation = realloc(pointer, next * item_size);
    if (!allocation) return NULL;
    *capacity = next;
    return allocation;
}

static bool append_text(text_buffer *out, markdown_text text)
{
    if (!text.length) return true;
    if (text.length >= SIZE_MAX - out->size) return false;
    char *buffer = grow_storage(out->data, &out->capacity, out->size + text.length + 1, 1);
    if (!buffer) return false;
    memcpy(buffer + out->size, text.text, text.length);
    out->size += text.length;
    out->data = buffer;
    return true;
}

static bool finish_text(text_buffer *out, markdown_text *text)
{
    if (!out->data) {
        out->data = malloc(1);
        if (!out->data) return false;
    }
    out->data[out->size] = '\0';
    *text = (markdown_text){out->data, out->size};
    out->data = NULL;
    return true;
}

static bool copy_text(markdown_text *destination, markdown_text source)
{
    text_buffer buffer = {0};
    const bool ok = append_text(&buffer, source) && finish_text(&buffer, destination);
    free(buffer.data);
    return ok;
}

char *_xui_markdown_strip(const char *text, size_t length, size_t *output_length)
{
    markdown_text current = {text, length};
    const char *owned = NULL;
    for (inline_kind kind = INLINE_LINK; kind <= INLINE_CODE; ++kind) {
        text_buffer out = {0};
        size_t start = 0;
        bool ok = true;
        // The plain-text API has always applied these four passes in order.
        for (size_t i = 0; i < current.length;) {
            inline_match match;
            if (match_inline(current, i, kind, false, &match)) {
                ok = append_text(&out, slice(current, start, i)) && append_text(&out, match.body);
                if (!ok) break;
                start = i = match.after;
            } else {
                ++i;
            }
        }
        ok = ok && append_text(&out, slice(current, start, current.length)) && finish_text(&out, &current);
        free((void *)owned);
        if (!ok) {
            free(out.data);
            return NULL;
        }
        owned = current.text;
    }
    *output_length = current.length;
    return (char *)owned;
}

static bool add_span(_xui_markdown_block *block, size_t start, size_t end, uint32_t kind)
{
    xui_markdown_span *spans = grow_storage(block->spans, &block->span_capacity,
        block->span_count + 1, sizeof(*spans));
    if (!spans) return false;
    block->spans = spans;
    spans[block->span_count++] = (xui_markdown_span){start, end, kind};
    return true;
}

static bool style_inline(_xui_markdown_block *block, text_buffer *out, markdown_text text, unsigned depth)
{
    if (depth == 8) return append_text(out, text);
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
        if (!append_text(out, slice(text, start, i))) return false;
        const size_t first = out->size;
        if (kind == INLINE_LINK || kind == INLINE_CODE) {
            if (!append_text(out, match.body)) return false;
            const uint32_t style = kind == INLINE_LINK ? XUI_MARKDOWN_LINK : XUI_MARKDOWN_INLINE_CODE;
            if (out->size > first && !add_span(block, first, out->size, style)) return false;
        } else if (!style_inline(block, out, match.body, depth + 1) ||
            !add_span(block, first, out->size, XUI_MARKDOWN_BOLD)) {
            return false;
        }
        start = i = match.after;
    }
    return append_text(out, slice(text, start, text.length));
}

static bool styled_row(_xui_markdown_block *block, _xui_markdown_role role, markdown_text text,
    markdown_text indent, const char *prefix)
{
    block->role = role;
    block->styled = true;
    text_buffer out = {0};
    const bool ok = append_text(&out, indent) &&
        (!prefix || append_text(&out, (markdown_text){prefix, strlen(prefix)})) &&
        style_inline(block, &out, text, 0) && finish_text(&out, &block->text);
    free(out.data);
    return ok;
}

static bool unescape_cell(markdown_text cell, markdown_text *output)
{
    text_buffer buffer = {0};
    size_t start = 0;
    for (size_t i = 0; i + 1 < cell.length; ++i) {
        if (cell.text[i] != '\\' || cell.text[i + 1] != '|') continue;
        if (!append_text(&buffer, slice(cell, start, i))) {
            free(buffer.data);
            return false;
        }
        start = ++i;
    }
    if (!buffer.data && !start) {
        output->text = _xui_markdown_strip(cell.text, cell.length, &output->length);
    } else {
        if (append_text(&buffer, slice(cell, start, cell.length)))
            output->text = _xui_markdown_strip(buffer.data, buffer.size, &output->length);
        free(buffer.data);
    }
    return output->text != NULL;
}

static bool table_cells(_xui_markdown_block *block, markdown_text body)
{
    if (body.length && body.text[0] == '|') body = slice(body, 1, body.length);
    if (body.length && body.text[body.length - 1] == '|') --body.length;
    block->separator = true;
    size_t start = 0;
    for (size_t i = 0; i <= body.length; ++i) {
        if (i < body.length && (body.text[i] != '|' || (i && body.text[i - 1] == '\\'))) continue;
        const markdown_text cell = trim(slice(body, start, i));
        block->separator = block->separator && table_separator(cell);
        markdown_text *cells = grow_storage(block->cells, &block->cell_capacity,
            block->cell_count + 1, sizeof(*cells));
        if (!cells) return false;
        block->cells = cells;
        markdown_text *target = &cells[block->cell_count++];
        *target = (markdown_text){0};
        if (!unescape_cell(cell, target)) return false;
        start = i + 1;
    }
    return true;
}

static bool classify(_xui_markdown_block *block, markdown_text line, bool loose)
{
    if (!line.length) return copy_text(&block->text, line);
    const markdown_text no_indent = {0};
    size_t hashes = 0;
    while (hashes < line.length && line.text[hashes] == '#') ++hashes;
    if (hashes && hashes < line.length && space(line.text[hashes])) {
        block->heading = hashes < 6 ? (uint32_t)hashes : 6;
        return styled_row(block, _XUI_MD_HEADING, slice(line, skip_space(line, hashes), line.length), no_indent, NULL);
    }
    if (horizontal_rule(line)) {
        block->role = _XUI_MD_RULE;
        return copy_text(&block->text, (markdown_text){"", 0});
    }
    const size_t first = skip_space(line, 0);
    if (first < line.length) {
        const char marker = line.text[first];
        if (marker == '>') {
            size_t start = first + 1;
            if (start < line.length && space(line.text[start])) ++start;
            return styled_row(block, _XUI_MD_QUOTE, slice(line, start, line.length), no_indent, "┃ ");
        }
        if ((marker == '-' || marker == '*' || marker == '+') && first + 1 < line.length &&
                space(line.text[first + 1])) {
            return styled_row(block, _XUI_MD_BULLET, slice(line, skip_space(line, first + 1), line.length),
                slice(line, 0, first), "• ");
        }
        size_t digit = first;
        while (digit < line.length && line.text[digit] >= '0' && line.text[digit] <= '9') ++digit;
        if (digit > first && digit + 1 < line.length && (line.text[digit] == '.' || line.text[digit] == ')') &&
                space(line.text[digit + 1])) {
            return styled_row(block, _XUI_MD_BULLET, slice(line, skip_space(line, digit + 1), line.length),
                slice(line, 0, digit + 1), " ");
        }
    }
    const markdown_text body = trim(line);
    const bool table = (body.length >= 2 && body.text[0] == '|' && body.text[body.length - 1] == '|') ||
        (loose && memchr(body.text, '|', body.length));
    if (!table) return styled_row(block, _XUI_MD_TEXT, line, no_indent, NULL);
    block->role = _XUI_MD_TABLE;
    const bool ok = loose ? styled_row(block, _XUI_MD_TABLE, line, no_indent, NULL) : copy_text(&block->text, line);
    return ok && table_cells(block, body);
}

static bool finish_fence(_xui_markdown_block *block)
{
    text_buffer out = {0};
    bool ok = true;
    for (size_t i = 0; i < block->line_count && ok; ++i) {
        ok = (!i || append_text(&out, (markdown_text){"\n", 1})) && append_text(&out, block->lines[i]);
    }
    ok = ok && finish_text(&out, &block->text);
    free(out.data);
    return ok;
}

static bool parse_blocks(xui_markdown_document *document, markdown_text text, bool loose)
{
    _xui_markdown_block *open = NULL;
    for (size_t start = 0; start < text.length;) {
        const size_t newline = find_mark(text, start, "\n", 1);
        markdown_text line = slice(text, start, newline);
        if (line.length && line.text[line.length - 1] == '\r') --line.length;
        if (newline == text.length && !line.length) break;
        start = newline < text.length ? newline + 1 : newline;
        markdown_text info = {0};
        const markdown_text fence = fence_run(line, &info);
        if (open) {
            if (fence.length >= open->fence.length && fence.text[0] == open->fence.text[0] && !info.length) {
                if (!finish_fence(open)) return false;
                open = NULL;
            } else {
                markdown_text *lines = grow_storage(open->lines, &open->line_capacity,
                    open->line_count + 1, sizeof(*lines));
                if (!lines) return false;
                open->lines = lines;
                lines[open->line_count++] = line;
            }
            continue;
        }
        _xui_markdown_block *blocks = grow_storage(document->blocks, &document->block_capacity,
            document->block_count + 1, sizeof(*blocks));
        if (!blocks) return false;
        document->blocks = blocks;
        _xui_markdown_block *block = &blocks[document->block_count++];
        *block = (_xui_markdown_block){0};
        if (fence.length) {
            open = block;
            block->role = _XUI_MD_CODE;
            block->fence = fence;
            block->info = info;
        } else if (!classify(block, line, loose)) {
            return false;
        }
    }
    return !open || finish_fence(open);
}

static void free_blocks(xui_markdown_document *document)
{
    for (size_t i = 0; i < document->block_count; ++i) {
        _xui_markdown_block *block = &document->blocks[i];
        for (size_t j = 0; j < block->cell_count; ++j) free((void *)block->cells[j].text);
        free(block->cells);
        free(block->lines);
        free(block->spans);
        free((void *)block->text.text);
    }
    free(document->blocks);
    document->blocks = NULL;
    document->block_count = 0;
}

xui_markdown_document *_xui_markdown_parse(const char *text, size_t length, bool loose)
{
    if ((!text && length) || length == SIZE_MAX) return NULL;
    xui_markdown_document *document = calloc(1, sizeof(*document));
    if (!document) return NULL;
    document->input = malloc(length + 1);
    if (document->input) {
        if (length) memcpy(document->input, text, length);
        document->input[length] = '\0';
        if (parse_blocks(document, (markdown_text){document->input, length}, loose)) return document;
    }
    xui_markdown_free(document);
    return NULL;
}

static bool rich_table(xui_markdown_row *row, const _xui_markdown_block *block, size_t columns, bool header)
{
    row->kind = XUI_MARKDOWN_PARAGRAPH;
    row->table_columns = (uint32_t)columns;
    row->table_header = header;
    text_buffer label = {0};
    bool ok = true;
    for (size_t i = 0; i < columns && ok; ++i) {
        if (i) ok = append_text(&label, (markdown_text){"\t", 1});
        if (i >= block->cell_count) continue;
        const markdown_text cell = block->cells[i];
        const size_t first = label.size;
        ok = ok && append_text(&label, cell);
        for (size_t j = first; j < label.size; ++j)
            if (label.data[j] == '\t') label.data[j] = ' ';
    }
    ok = ok && finish_text(&label, &row->text);
    free(label.data);
    if (!ok) return false;
    if (header && row->text.length) {
        xui_markdown_span *span = malloc(sizeof(*span));
        if (!span) return false;
        *span = (xui_markdown_span){0, row->text.length, XUI_MARKDOWN_BOLD};
        row->spans = span;
        row->span_count = 1;
    }
    return true;
}

static void rich_block(_xui_markdown_rich_row *output, _xui_markdown_block *block)
{
    xui_markdown_row *row = &output->row;
    row->text = block->text;
    block->text = (markdown_text){0};
    row->heading_level = block->heading;
    row->kind = block->role == _XUI_MD_CODE ? XUI_MARKDOWN_CODE :
        block->role == _XUI_MD_HEADING ? XUI_MARKDOWN_HEADING :
        block->role == _XUI_MD_RULE ? XUI_MARKDOWN_RULE : XUI_MARKDOWN_PARAGRAPH;
    if (row->kind == XUI_MARKDOWN_CODE) {
        row->info = block->info;
        size_t last = 0;
        while (last < row->info.length && !space(row->info.text[last])) ++last;
        row->language = slice(row->info, 0, last);
    }
    for (size_t i = 0; i < block->span_count; ++i) {
        const xui_markdown_span span = block->spans[i];
        if (span.end > span.start) block->spans[row->span_count++] = span;
    }
    row->spans = block->spans;
    block->spans = NULL;
    output->styled = block->styled;
}

static bool compile_rows(xui_markdown_document *document)
{
    if (!document->block_count) return true;
    document->rows = calloc(document->block_count, sizeof(*document->rows));
    if (!document->rows) return false;
    size_t columns = 0, separator_index = SIZE_MAX;
    for (size_t i = 0; i < document->block_count; ++i) {
        _xui_markdown_block *block = &document->blocks[i];
        const _xui_markdown_block *next = i + 1 < document->block_count ? &document->blocks[i + 1] : NULL;
        const bool header_candidate = block->cell_count && block->cell_count <= 128 && !block->separator;
        const bool header_present = !header_candidate || (next && next->cell_count);
        const bool header = header_candidate && next && next->separator && next->cell_count == block->cell_count;
        if (header) {
            columns = block->cell_count;
            separator_index = i + 1;
        }
        if (i == separator_index) continue;
        _xui_markdown_rich_row *output = &document->rows[document->row_count++];
        if (columns && block->cell_count && !block->separator) {
            if (!rich_table(&output->row, block, columns, header)) return false;
            output->header_present = header_present;
        } else {
            columns = 0;
            rich_block(output, block);
        }
    }
    return true;
}

xui_markdown_document *xui_markdown_compile(const char *text, size_t length)
{
    xui_markdown_document *document = _xui_markdown_parse(text, length, true);
    if (!document) return NULL;
    if (!compile_rows(document)) {
        xui_markdown_free(document);
        return NULL;
    }
    free_blocks(document);
    return document;
}

size_t xui_markdown_row_count(const xui_markdown_document *document)
{
    return document ? document->row_count : 0;
}

const xui_markdown_row *xui_markdown_row_at(const xui_markdown_document *document, size_t index)
{
    return document && index < document->row_count ? &document->rows[index].row : NULL;
}

void xui_markdown_free(xui_markdown_document *document)
{
    if (!document) return;
    free_blocks(document);
    for (size_t i = 0; i < document->row_count; ++i) {
        free((void *)document->rows[i].row.text.text);
        free((void *)document->rows[i].row.spans);
    }
    free(document->rows);
    free(document->input);
    free(document);
}
