#include "xui_app.h"
#include <windows.h>
#include <shlobj.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>

static bool encode(const wchar_t *path, char *out, size_t cap)
{
    return out && cap && cap <= INT_MAX &&
        WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, path, -1, out, (int)cap, NULL, NULL) > 0;
}

bool xui_app_executable_dir(char *out, size_t cap)
{
    wchar_t path[32768];
    DWORD n = GetModuleFileNameW(NULL, path, ARRAYSIZE(path));
    if (!n || n >= ARRAYSIZE(path)) return false;
    wchar_t *end = wcsrchr(path, L'\\');
    if (!end) return false;
    if (end == path + 2 && path[1] == L':') ++end;
    *end = 0;
    return encode(path, out, cap);
}

bool xui_app_resource_dir(char *out, size_t cap) { return xui_app_executable_dir(out, cap); }
bool xui_app_is_bundle(void) { return false; }

static bool user_dir(int id, const char *name, char *out, size_t cap)
{
    wchar_t path[MAX_PATH];
    if (!name || !*name || !strcmp(name, ".") || !strcmp(name, "..") || strpbrk(name, "\\/:") ||
        SHGetFolderPathW(NULL, id, NULL, SHGFP_TYPE_CURRENT, path) != S_OK || !encode(path, out, cap))
        return false;
    size_t n = strlen(out);
    if (cap - n < strlen(name) + 2) return false;
    out[n++] = '\\';
    memcpy(out + n, name, strlen(name) + 1);
    return true;
}

bool xui_app_config_dir(const char *name, char *out, size_t cap)
{ return user_dir(CSIDL_APPDATA, name, out, cap); }
bool xui_app_cache_dir(const char *name, char *out, size_t cap)
{ return user_dir(CSIDL_LOCAL_APPDATA, name, out, cap); }

static wchar_t *decode(const char *s)
{
    int n = s ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0) : 0;
    wchar_t *w = n ? malloc(sizeof(*w) * (size_t)n) : NULL;
    if (w) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n);
    return w;
}

bool xui_app_message(const char *title, const char *text, xui_message_kind kind)
{
    static const UINT flags[] = {MB_ICONINFORMATION, MB_ICONWARNING, MB_ICONERROR, MB_OKCANCEL | MB_ICONQUESTION};
    if ((unsigned)kind >= ARRAYSIZE(flags)) return false;
    wchar_t *caption = decode(title), *body = decode(text);
    bool ok = caption && body && MessageBoxW(NULL, body, caption, flags[kind]) == IDOK;
    free(caption);
    free(body);
    return ok;
}
