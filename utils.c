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
#include <unistd.h>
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

static bool is_path_separator(xui_path_char ch)
{
#ifdef _WIN32
    if (ch == '\\') return true;
#endif
    return ch == '/';
}

static size_t path_drive_prefix(const xui_path_char *path, size_t length)
{
#ifdef _WIN32
    if (length >= 2 && path[1] == ':') return 2;
#else
    (void)path;
    (void)length;
#endif
    return 0;
}

static size_t file_directory_length(const xui_path_char *path, size_t length)
{
    for (size_t i = length; i > 0; --i) {
        if (is_path_separator(path[i - 1])) return i;
    }
    return path_drive_prefix(path, length);
}

/* Copy a directory portion and add a separator unless it is a bare drive. */
static size_t copy_directory_prefix(xui_path_char *out, const xui_path_char *path, size_t length)
{
    memcpy(out, path, length * sizeof(*out));
    if (length && !is_path_separator(path[length - 1]) && length != path_drive_prefix(path, length)) {
#ifdef _WIN32
        out[length++] = '\\';
#else
        out[length++] = '/';
#endif
    }
    return length;
}

/* Uses the one-level enumeration approach in xnet2lua's xutils.list_dir. */
#ifdef _WIN32
static int read_directory(const wchar_t *path, xui_directory *out)
{
    const size_t length = wcslen(path);
    if (length > SIZE_MAX / sizeof(*path) - 3) return XUI_DIR_NO_MEMORY;
    wchar_t *pattern = malloc((length + 3) * sizeof(*pattern));
    if (!pattern) return XUI_DIR_NO_MEMORY;
    size_t end = copy_directory_prefix(pattern, path, length);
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

enum { TEMP_SUFFIX_CAPACITY = 40 };

#ifdef _WIN32
static bool write_and_replace(const wchar_t *path, wchar_t *temporary, size_t prefix, const char *data, size_t size)
{
    static volatile LONG sequence;
    HANDLE file = INVALID_HANDLE_VALUE;
    for (unsigned attempt = 0; attempt < 32; ++attempt) {
        const unsigned long id = (unsigned long)InterlockedIncrement(&sequence);
        if (swprintf(temporary + prefix, TEMP_SUFFIX_CAPACITY, L".xui-write-%08lx-%08lx.tmp",
                (unsigned long)GetCurrentProcessId(), id) < 0) return false;
        file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file != INVALID_HANDLE_VALUE) break;
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_EXISTS && error != ERROR_ALREADY_EXISTS) return false;
    }
    if (file == INVALID_HANDLE_VALUE) return false;

    bool complete = true;
    while (size) {
        const DWORD chunk = (DWORD)(size > 65536 ? 65536 : size);
        DWORD written;
        if (!WriteFile(file, data, chunk, &written, NULL) || !written) {
            complete = false;
            break;
        }
        data += written;
        size -= written;
    }
    if (!CloseHandle(file)) complete = false;
    if (complete) {
        for (unsigned attempt = 0; ; ++attempt) {
            if (MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING)) return true;
            const DWORD error = GetLastError();
            /* A reader opened without FILE_SHARE_DELETE can make the rename return either error. */
            if (attempt == 4 || (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION)) break;
            Sleep(1);
        }
    }
    DeleteFileW(temporary);
    return false;
}
#else
static bool write_and_replace(const char *path, char *temporary, size_t prefix, const char *data, size_t size)
{
    memcpy(temporary + prefix, ".xui-write-XXXXXX", sizeof(".xui-write-XXXXXX"));
    const int file = mkstemp(temporary);
    if (file < 0) return false;

    bool complete = true;
    while (size) {
        const size_t chunk = size > 65536 ? 65536 : size;
        const ssize_t written = write(file, data, chunk);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            complete = false;
            break;
        }
        data += written;
        size -= (size_t)written;
    }
    if (close(file) != 0) complete = false;
    if (complete && rename(temporary, path) == 0) return true;
    unlink(temporary);
    return false;
}
#endif

bool xui_write_file_atomic(const xui_path_char *path, const void *data, size_t size)
{
    if (!path || !*path || (!data && size)) return false;
#ifdef _WIN32
    const size_t length = wcslen(path);
#else
    const size_t length = strlen(path);
#endif
    const size_t prefix = file_directory_length(path, length);
    if (!path[prefix] || prefix > SIZE_MAX / sizeof(*path) - TEMP_SUFFIX_CAPACITY) return false;
    xui_path_char *temporary = malloc((prefix + TEMP_SUFFIX_CAPACITY) * sizeof(*temporary));
    if (!temporary) return false;
    const size_t end = copy_directory_prefix(temporary, path, prefix);
    const bool written = write_and_replace(path, temporary, end, data, size);
    free(temporary);
    return written;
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

static bool utf8_continuation(unsigned char byte)
{
    return (byte & 0xc0) == 0x80;
}

bool xui_utf8_is_boundary(const char *text, size_t length, size_t offset)
{
    return offset <= length && (offset == length || !utf8_continuation((unsigned char)text[offset]));
}

static size_t utf8_sequence_width(const unsigned char *text, size_t length)
{
    const unsigned char lead = text[0];
    if (lead < 0x80) return 1;
    const size_t width = lead >= 0xc2 && lead <= 0xdf ? 2 :
        lead >= 0xe0 && lead <= 0xef ? 3 : lead >= 0xf0 && lead <= 0xf4 ? 4 : 0;
    if (!width || width > length) return 0;
    for (size_t i = 1; i < width; ++i) {
        if (!utf8_continuation(text[i])) return 0;
    }
    if ((lead == 0xe0 && text[1] < 0xa0) || (lead == 0xed && text[1] > 0x9f) ||
        (lead == 0xf0 && text[1] < 0x90) || (lead == 0xf4 && text[1] > 0x8f)) return 0;
    return width;
}

bool xui_utf8_utf16_length(const char *text, size_t length, size_t *units)
{
    size_t count = 0;
    for (size_t i = 0; i < length;) {
        const size_t width = utf8_sequence_width((const unsigned char *)text + i, length - i);
        if (!width) return false;
        count += width == 4 ? 2 : 1;
        i += width;
    }
    *units = count;
    return true;
}

bool xui_utf8_offset_from_utf16(const char *text, size_t length, size_t index, bool round_down, size_t *offset)
{
    size_t byte = 0;
    while (index && byte < length) {
        const size_t width = utf8_sequence_width((const unsigned char *)text + byte, length - byte);
        if (!width) return false;
        const size_t units = width == 4 ? 2 : 1;
        if (index < units) {
            if (!round_down) return false;
            *offset = byte;
            return true;
        }
        index -= units;
        byte += width;
    }
    if (index) return false;
    *offset = byte;
    return true;
}

bool xui_valid_rgba8(const void *pixels, size_t byte_count, uint32_t width, uint32_t height, size_t pitch)
{
    return pixels && width && height && pitch / 4 >= width && byte_count / pitch >= height;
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

wchar_t *xui_utf8_to_utf16_alloc(const char *text, size_t length)
{
    size_t units;
    if ((!text && length) || xui_utf8_to_utf16(text, length, NULL, 0, &units) ||
        units >= SIZE_MAX / sizeof(wchar_t)) return NULL;
    wchar_t *wide = malloc((units + 1) * sizeof(*wide));
    if (!wide) return NULL;
    if (xui_utf8_to_utf16(text, length, wide, units, &units)) {
        free(wide);
        return NULL;
    }
    wide[units] = L'\0';
    return wide;
}

char *xui_utf16_to_utf8_alloc(const wchar_t *text, size_t length)
{
    size_t bytes;
    if ((!text && length) || xui_utf16_to_utf8(text, length, NULL, 0, &bytes) || bytes == SIZE_MAX) return NULL;
    char *utf8 = malloc(bytes + 1);
    if (!utf8) return NULL;
    if (xui_utf16_to_utf8(text, length, utf8, bytes, &bytes)) {
        free(utf8);
        return NULL;
    }
    utf8[bytes] = '\0';
    return utf8;
}
#endif
