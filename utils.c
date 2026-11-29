#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif

#include "utils.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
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

xui_file_result xui_read_file(const xui_path_char *path, size_t max_bytes, char **data, size_t *size)
{
    *data = NULL;
    *size = 0;
    if (!path || !*path) return XUI_FILE_IO_ERROR;
#ifdef _WIN32
    FILE *file = _wfopen(path, L"rb");
#else
    FILE *file = fopen(path, "rb");
#endif
    if (!file) return XUI_FILE_IO_ERROR;

    char block[8192];
    char *buffer = NULL;
    size_t used = 0, capacity = 0;
    xui_file_result result = XUI_FILE_OK;
    while (used < max_bytes) {
        size_t count = max_bytes - used;
        if (count > sizeof(block)) count = sizeof(block);
        const size_t bytes = fread(block, 1, count, file);
        if (ferror(file)) {
            result = XUI_FILE_IO_ERROR;
            break;
        }
        if (used + bytes > capacity) {
            size_t next = capacity > max_bytes / 2 ? max_bytes : capacity * 2;
            if (next < used + bytes) next = used + bytes;
            char *grown = realloc(buffer, next);
            if (!grown) {
                result = XUI_FILE_NO_MEMORY;
                break;
            }
            buffer = grown;
            capacity = next;
        }
        if (bytes) memcpy(buffer + used, block, bytes);
        used += bytes;
        if (bytes < count) break;
    }
    if (result == XUI_FILE_OK && used == max_bytes) {
        if (fgetc(file) != EOF) result = XUI_FILE_TOO_LARGE;
        else if (ferror(file)) result = XUI_FILE_IO_ERROR;
    }
    fclose(file);
    if (result != XUI_FILE_OK) {
        free(buffer);
        return result;
    }
    *data = buffer;
    *size = used;
    return XUI_FILE_OK;
}

bool xui_parse_hex(const char *digits, size_t length, uint32_t *value)
{
    if (!length || length > 8) return false;
    uint32_t parsed = 0;
    for (size_t i = 0; i < length; ++i) {
        unsigned digit;
        const char ch = digits[i];
        if (ch >= '0' && ch <= '9') digit = ch - '0';
        else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
        else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;
        else return false;
        parsed = (parsed << 4) | digit;
    }
    *value = parsed;
    return true;
}

#ifdef _WIN32
int xui_utf8_to_utf16(const char *text, size_t length, wchar_t *out, size_t capacity, size_t *written)
{
    *written = 0;
    if (length > INT_MAX || capacity > INT_MAX || (!out && capacity)) return ERROR_INVALID_PARAMETER;
    if (!length) return 0;
    if (out && !capacity) return ERROR_INSUFFICIENT_BUFFER;
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, (int)length, out, (int)capacity);
    if (!count) return (int)GetLastError();
    *written = (size_t)count;
    return 0;
}

int xui_utf16_to_utf8(const wchar_t *text, size_t length, char *out, size_t capacity, size_t *written)
{
    *written = 0;
    if (length > INT_MAX || capacity > INT_MAX || (!out && capacity)) return ERROR_INVALID_PARAMETER;
    if (!length) return 0;
    if (out && !capacity) return ERROR_INSUFFICIENT_BUFFER;
    const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, (int)length, out, (int)capacity,
        NULL, NULL);
    if (!count) return (int)GetLastError();
    *written = (size_t)count;
    return 0;
}
#endif
