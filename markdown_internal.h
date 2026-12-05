#ifndef XUI_MARKDOWN_INTERNAL_H
#define XUI_MARKDOWN_INTERNAL_H

#include "markdown.h"
#include <stdbool.h>

typedef enum {
    _XUI_MD_TEXT, _XUI_MD_HEADING, _XUI_MD_BULLET, _XUI_MD_QUOTE, _XUI_MD_RULE, _XUI_MD_TABLE,
    _XUI_MD_CODE
} _xui_markdown_role;

typedef struct {
    xui_markdown_text text, fence, info;
    xui_markdown_span *spans;
    xui_markdown_text *cells, *lines;
    size_t span_count, cell_count, line_count;
    size_t span_capacity, cell_capacity, line_capacity;
    uint32_t heading;
    _xui_markdown_role role;
    bool styled, separator;
} _xui_markdown_block;

typedef struct {
    xui_markdown_row row;
    bool styled, header_present;
} _xui_markdown_rich_row;

struct xui_markdown_document {
    char *input;
    _xui_markdown_block *blocks;
    _xui_markdown_rich_row *rows;
    size_t block_count, block_capacity, row_count;
};

xui_markdown_document *_xui_markdown_parse(const char *text, size_t length, bool loose);
char *_xui_markdown_strip(const char *text, size_t length, size_t *output_length);

#endif
