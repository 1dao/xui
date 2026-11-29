#ifndef XUI_UTILS_H
#define XUI_UTILS_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef _WIN32
typedef wchar_t xui_path_char;
#else
typedef char xui_path_char;
#endif

typedef struct {
    xui_path_char *name;
    bool directory, link, hidden;
} xui_directory_entry;

typedef struct {
    xui_directory_entry *entries;
    size_t count;
} xui_directory;

/* Reads one level without following entry links, in native enumeration order.
 * Paths and names are UTF-16 on Windows and filesystem bytes on POSIX.
 * Pass an empty output. Returns zero on success or a native error code,
 * leaving an empty output on failure. */
int xui_list_directory(const xui_path_char *path, xui_directory *out);
void xui_free_directory(xui_directory *directory);

/* Returns a malloc-owned copy or NULL on failure or NULL input. */
char *xui_copy_string(const char *text);

#ifdef __cplusplus
}
#endif
#endif
