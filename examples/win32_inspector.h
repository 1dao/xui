#ifndef XUI_WIN32_INSPECTOR_H
#define XUI_WIN32_INSPECTOR_H

#include "win32_settings.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    XUI_INSPECTOR_CLOSED, XUI_INSPECTOR_WORKSPACE, XUI_INSPECTOR_MODELS, XUI_INSPECTOR_TOOLS, XUI_INSPECTOR_LOGS
} xui_win32_inspector_page;

typedef struct {
    HWND owner, tree, title, description, action, combo, model_tab;
    const codua_chat_palette *palette;
    unsigned short port;
    const wchar_t *route;
    xui_chat_settings_fn settings;
    void *settings_context;
    xui_win32_settings_reply models, tools, logs;
    ULONGLONG tools_refresh_at, log_refresh_at;
} xui_win32_inspector;

void xui_win32_inspector_dispose(xui_win32_inspector *inspector);
bool xui_win32_inspector_update_model_tab(const xui_win32_inspector *inspector);
void xui_win32_inspector_refresh(xui_win32_inspector *inspector, xui_win32_inspector_page page,
    bool from_button, bool waiting);
void xui_win32_inspector_activate(xui_win32_inspector *inspector, xui_win32_inspector_page page, LPARAM token);
void xui_win32_inspector_poll(xui_win32_inspector *inspector, xui_win32_inspector_page page, bool waiting);

#ifdef __cplusplus
}
#endif
#endif
