#ifndef XUI_WIN32_CONTROLS_H
#define XUI_WIN32_CONTROLS_H

#include "ui.h"
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The drawing functions take device-pixel coordinates. GDI ignores alpha. */
COLORREF xui_win32_color(xui_color color);
void xui_win32_paint_rect(HDC dc, RECT bounds, xui_color fill, xui_color outline);
void xui_win32_paint_rounded_rect(HDC dc, RECT bounds, int diameter, xui_color fill, xui_color outline);
void xui_win32_paint_control_text(HDC dc, HWND control, RECT bounds, const wchar_t *text, int length,
                                  xui_color color, UINT alignment);
void xui_win32_paint_three_marks(HDC dc, POINT center, int width, int height, int step, xui_color color);
void xui_win32_paint_chevron(HDC dc, POINT center, int half_width, bool up, xui_color color);

/* Call before the default window procedure handles WM_WINDOWPOSCHANGING. */
void xui_win32_fit_dropdown(HWND popup, HWND anchor, HWND host, WINDOWPOS *position);

typedef struct {
    int radius; /* Logical pixels at 96 DPI. */
    xui_color background, outline;
} xui_win32_popup_style;

bool xui_win32_round_popup(HWND popup, UINT dpi, int radius);
/* Intersects a client DC with the inside of the rounded frame. The caller owns the DC state. */
void xui_win32_clip_popup_client(HWND popup, HDC dc, UINT dpi, int radius);
/* Call after native handling of WM_PAINT, WM_NCPAINT or WM_PRINT. */
void xui_win32_repaint_popup_outline(HWND popup, UINT message, WPARAM wparam, LPARAM lparam, UINT dpi,
                                     xui_win32_popup_style style);

/* The tooltip follows the owner's lifetime. Keep its text valid until then. */
HWND xui_win32_create_tooltip(HWND owner, HWND control, HINSTANCE instance, const wchar_t *text);

typedef struct xui_win32_edit_scrollbar xui_win32_edit_scrollbar;
typedef struct {
    xui_color track, thumb, disabled_thumb;
} xui_win32_scrollbar_colors;

/* For a multiline Win32 EDIT without WS_VSCROLL. The caller owns the handle
 * and reserves XUI_SCROLLBAR_GUTTER in the editor's right text margin. */
xui_win32_edit_scrollbar *xui_win32_edit_scrollbar_create(HWND editor, HINSTANCE instance,
                                                         xui_win32_scrollbar_colors colors);
void xui_win32_edit_scrollbar_destroy(xui_win32_edit_scrollbar *scrollbar);
void xui_win32_edit_scrollbar_set_colors(xui_win32_edit_scrollbar *scrollbar, xui_win32_scrollbar_colors colors);
void xui_win32_edit_scrollbar_layout(xui_win32_edit_scrollbar *scrollbar);
void xui_win32_edit_scrollbar_sync(xui_win32_edit_scrollbar *scrollbar);
HWND xui_win32_edit_scrollbar_window(const xui_win32_edit_scrollbar *scrollbar);

#ifdef __cplusplus
}
#endif
#endif
