#ifndef XUI_EXAMPLE_WORKSPACE_DIRECTORY_H
#define XUI_EXAMPLE_WORKSPACE_DIRECTORY_H

#include "utils.h"

typedef struct {
    xui_path_char *name;
    bool directory, link, hidden;
} workspace_directory_entry;

typedef struct {
    workspace_directory_entry *entries;
    size_t count;
} workspace_directory;

/* Reads one level without following entry links, in native enumeration order.
 * Paths and names are UTF-16 on Windows and filesystem bytes on POSIX.
 * Pass an empty output. Returns zero on success or a native error code,
 * leaving an empty output on failure. */
int workspace_list_directory(const xui_path_char *path, workspace_directory *out);
void workspace_free_directory(workspace_directory *directory);

#endif
