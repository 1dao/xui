#ifndef XUI_WIN32_SURFACE_H
#define XUI_WIN32_SURFACE_H

#include "ui.h"
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xui_win32_surface xui_win32_surface;
HRESULT xui_win32_surface_create(HWND window, xui_win32_surface **out);
void xui_win32_surface_destroy(xui_win32_surface *surface);
HRESULT xui_win32_surface_draw(xui_win32_surface *surface, HWND window, xui_ui *ui);

#ifdef __cplusplus
}
#endif
#endif
