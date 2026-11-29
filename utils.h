#ifndef XUI_UTILS_H
#define XUI_UTILS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

typedef enum {
    XUI_FILE_OK, XUI_FILE_IO_ERROR, XUI_FILE_TOO_LARGE, XUI_FILE_NO_MEMORY
} xui_file_result;

/* Reads raw bytes up to max_bytes. A successful empty file returns NULL and
 * zero. The caller owns the buffer. Failures also clear both outputs. */
xui_file_result xui_read_file(const xui_path_char *path, size_t max_bytes, char **data, size_t *size);

/* Publishes bytes by replacing the destination with a file from the same directory.
 * A failed write leaves the previous destination in place. A null data pointer
 * is valid for an empty file. This guarantees atomic visibility, not durability. */
bool xui_write_file_atomic(const xui_path_char *path, const void *data, size_t size);

/* Parses one to eight ASCII hex digits without a prefix. */
bool xui_parse_hex(const char *digits, size_t length, uint32_t *value);

#ifdef _WIN32
/* Strict conversion of explicitly sized strings. Pass NULL and zero capacity
 * to query the required length. Lengths exclude any caller-added terminator.
 * Returns zero or a native Win32 error code. */
int xui_utf8_to_utf16(const char *text, size_t length, wchar_t *out, size_t capacity, size_t *written);
int xui_utf16_to_utf8(const wchar_t *text, size_t length, char *out, size_t capacity, size_t *written);
#endif

/* Returns a malloc-owned copy or NULL on failure or NULL input. */
char *xui_copy_string(const char *text);

#ifdef __cplusplus
}
#endif
#endif
