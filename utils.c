#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif

#include "utils.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <wchar.h>
#define XUI_DIR_NO_MEMORY ERROR_NOT_ENOUGH_MEMORY
#define XUI_DIR_INVALID_PATH ERROR_INVALID_PARAMETER
#else
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#define XUI_DIR_NO_MEMORY ENOMEM
#define XUI_DIR_INVALID_PATH EINVAL
#endif

char *xui_copy_string(const char *text)
{
    if (!text) return NULL;
    size_t bytes = strlen(text) + 1;
    char *copy = malloc(bytes);
    if (copy) memcpy(copy, text, bytes);
    return copy;
}

void xui_free_directory(xui_directory *directory)
{
    for (size_t i = 0; i < directory->count; ++i) free(directory->entries[i].name);
    free(directory->entries);
    *directory = (xui_directory){0};
}

static bool is_dot_entry(const xui_path_char *name)
{
    return name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]));
}

static bool append_entry(xui_directory *out, size_t *capacity, const xui_path_char *name,
                         bool directory, bool link, bool hidden)
{
    if (out->count == *capacity) {
        if (*capacity > SIZE_MAX / sizeof(*out->entries) / 2) return false;
        const size_t next = *capacity ? *capacity * 2 : 16;
        xui_directory_entry *entries = realloc(out->entries, next * sizeof(*entries));
        if (!entries) return false;
        out->entries = entries;
        *capacity = next;
    }
#ifdef _WIN32
    const size_t bytes = (wcslen(name) + 1) * sizeof(*name);
    xui_path_char *copy = malloc(bytes);
    if (copy) memcpy(copy, name, bytes);
#else
    xui_path_char *copy = xui_copy_string(name);
#endif
    if (!copy) return false;
    out->entries[out->count++] = (xui_directory_entry){copy, directory, link, hidden};
    return true;
}

/* Uses the one-level enumeration approach in xnet2lua's xutils.list_dir. */
#ifdef _WIN32
static int read_directory(const wchar_t *path, xui_directory *out)
{
    const size_t length = wcslen(path);
    if (length > SIZE_MAX / sizeof(*path) - 3) return XUI_DIR_NO_MEMORY;
    wchar_t *pattern = malloc((length + 3) * sizeof(*pattern));
    if (!pattern) return XUI_DIR_NO_MEMORY;
    memcpy(pattern, path, length * sizeof(*pattern));
    size_t end = length;
    if (path[length - 1] != L'\\' && path[length - 1] != L'/' && !(length == 2 && path[1] == L':'))
        pattern[end++] = L'\\';
    pattern[end++] = L'*';
    pattern[end] = L'\0';

    WIN32_FIND_DATAW entry;
    HANDLE search = FindFirstFileW(pattern, &entry);
    DWORD error = search == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
    free(pattern);
    if (search == INVALID_HANDLE_VALUE) {
        if (error == ERROR_FILE_NOT_FOUND) {
            DWORD attrs = GetFileAttributesW(path);
            if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) return 0;
        }
        return (int)error;
    }

    size_t capacity = 0;
    do {
        if (is_dot_entry(entry.cFileName)) continue;
        const DWORD attrs = entry.dwFileAttributes;
        if (!append_entry(out, &capacity, entry.cFileName, (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0,
                (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0, (attrs & FILE_ATTRIBUTE_HIDDEN) != 0)) {
            error = XUI_DIR_NO_MEMORY;
            break;
        }
    } while (FindNextFileW(search, &entry));
    if (!error) {
        error = GetLastError();
        if (error == ERROR_NO_MORE_FILES) error = ERROR_SUCCESS;
    }
    FindClose(search);
    return (int)error;
}
#else
static int read_directory(const char *path, xui_directory *out)
{
    DIR *directory = opendir(path);
    if (!directory) return errno;
    size_t capacity = 0;
    int error;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (!entry) {
            error = errno;
            break;
        }
        if (is_dot_entry(entry->d_name)) continue;
        struct stat info;
        if (fstatat(dirfd(directory), entry->d_name, &info, AT_SYMLINK_NOFOLLOW) != 0) {
            if (errno == ENOENT) continue;
            error = errno;
            break;
        }
        bool hidden = entry->d_name[0] == '.';
#if defined(__APPLE__) && defined(UF_HIDDEN)
        hidden = hidden || (info.st_flags & UF_HIDDEN);
#endif
        if (!append_entry(out, &capacity, entry->d_name, S_ISDIR(info.st_mode), S_ISLNK(info.st_mode), hidden)) {
            error = XUI_DIR_NO_MEMORY;
            break;
        }
    }
    closedir(directory);
    return error;
}
#endif

int xui_list_directory(const xui_path_char *path, xui_directory *out)
{
    *out = (xui_directory){0};
    if (!path || !*path) return XUI_DIR_INVALID_PATH;
    const int error = read_directory(path, out);
    if (error) xui_free_directory(out);
    return error;
}
