#ifndef XUI_MARKDOWN_H
#define XUI_MARKDOWN_H

#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#if defined(XUI_MARKDOWN_BUILD_DLL)
#define XUI_MARKDOWN_API __declspec(dllexport)
#elif defined(XUI_MARKDOWN_USE_DLL)
#define XUI_MARKDOWN_API __declspec(dllimport)
#endif
#elif defined(XUI_MARKDOWN_BUILD_DLL)
#define XUI_MARKDOWN_API __attribute__((visibility("default")))
#endif
#ifndef XUI_MARKDOWN_API
#define XUI_MARKDOWN_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xui_markdown_document xui_markdown_document;

typedef struct {
    const char *text;
    size_t length;
} xui_markdown_text;

enum {
    XUI_MARKDOWN_PARAGRAPH, XUI_MARKDOWN_HEADING, XUI_MARKDOWN_RULE, XUI_MARKDOWN_CODE
};

enum { XUI_MARKDOWN_BOLD, XUI_MARKDOWN_INLINE_CODE, XUI_MARKDOWN_LINK };

typedef struct {
    size_t start, end; /* Zero-based half-open UTF-8 byte range. */
    uint32_t kind;
} xui_markdown_span;

typedef struct {
    xui_markdown_text text;
    xui_markdown_text language; /* First token after a code fence. */
    xui_markdown_text info;     /* Full code fence info string. */
    const xui_markdown_span *spans;
    size_t span_count;
    uint32_t kind, heading_level, table_columns, table_header;
} xui_markdown_row;

/* Compile lightweight Markdown into display rows with UTF-8 byte offsets.
 * Input can be released after the call. NULL is accepted for empty input.
 * Returns NULL on allocation failure or invalid arguments. */
XUI_MARKDOWN_API xui_markdown_document *xui_markdown_compile(const char *text, size_t length);
XUI_MARKDOWN_API size_t xui_markdown_row_count(const xui_markdown_document *document);
/* The row, slices, and spans are borrowed until xui_markdown_free(). A table
 * row uses tabs between cells. All text slices use explicit lengths. */
XUI_MARKDOWN_API const xui_markdown_row *xui_markdown_row_at(const xui_markdown_document *document, size_t index);
XUI_MARKDOWN_API void xui_markdown_free(xui_markdown_document *document);

#ifdef __cplusplus
}
#endif

#endif
