#ifndef XUI_WIN32_SETTINGS_H
#define XUI_WIN32_SETTINGS_H

#include "win32_chat.h"
#include "chat_view.h"
#include "win32.h"
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    wchar_t **fields;
    size_t count;
} xui_win32_settings_reply;

/* When callback is present it handles the request synchronously. Otherwise
 * send it to the standalone app's loopback settings endpoint. */
bool xui_win32_settings_request(unsigned short port, const wchar_t *route,
    xui_chat_settings_fn callback, void *context, const wchar_t *const *fields, size_t count,
    xui_win32_settings_reply *reply);
void xui_win32_settings_dispose(xui_win32_settings_reply *reply);

enum { XUI_WIN32_PALETTE_FIELDS = 10 };
#define XUI_WIN32_PALETTE_DEFAULT ((DWORD)0xffffffffu)

typedef struct {
    DWORD values[XUI_WIN32_PALETTE_FIELDS];
} xui_win32_palette;

typedef bool (*xui_win32_apply_palette_fn)(void *context, codua_chat_theme theme, const xui_win32_palette *palette);

codua_chat_theme xui_win32_load_chat_theme(void);
void xui_win32_save_chat_theme(codua_chat_theme theme);
xui_win32_palette xui_win32_palette_default(void);
xui_win32_palette xui_win32_load_palette(codua_chat_theme theme, const wchar_t *key);
bool xui_win32_palette_equal(const xui_win32_palette *left, const xui_win32_palette *right);
bool xui_win32_parse_palette_color(const wchar_t *text, DWORD *value);
const wchar_t *xui_win32_palette_label(size_t field);
codua_chat_palette xui_win32_chat_palette(codua_chat_theme theme, const xui_win32_palette *palette);
xui_win32_form_style xui_win32_settings_form_style(const codua_chat_palette *colors);

/* A NULL key uses the application's normal registry key. */
bool xui_win32_edit_palette(HWND owner, codua_chat_theme theme, const wchar_t *key,
    const xui_win32_form_style *style, xui_win32_palette *overrides,
    xui_win32_apply_palette_fn apply, void *context);

#ifdef __cplusplus
}
#endif
#endif
