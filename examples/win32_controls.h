#ifndef XUI_WIN32_CONTROLS_H
#define XUI_WIN32_CONTROLS_H

#include "win32.h"
#include "win32_inspector.h"
#include "win32_settings.h"
#include "win32_workspace.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    HWND items[CODUA_CONTROL_COUNT];
    HWND title, description, action, close, tree;
    HWND owner, ime_editor;
    xui_ui *ui;
    xui_widget_id transcript;
    xui_win32_edit_scrollbar *scrollbar;
    HFONT font, inspector_font;
    HIMAGELIST images;
    HBRUSH field_brush, search_brush;
    UINT font_dpi;
    codua_chat_theme theme;
    codua_chat_palette colors;
} xui_win32_chat_controls;

enum { XUI_WIN32_CHAT_POPUP_RADIUS = 6 };
xui_win32_edit_frame xui_win32_chat_sidebar_frame(const codua_chat_palette *colors);
xui_win32_combo_style xui_win32_chat_model_style(const codua_chat_palette *colors);
void xui_win32_chat_controls_dispose(xui_win32_chat_controls *controls);
bool xui_win32_chat_controls_create(xui_win32_chat_controls *controls, HWND owner, HINSTANCE instance,
    xui_ui *ui, xui_widget_id transcript, xui_chat_error *error);
bool xui_win32_chat_controls_attach_scrollbar(xui_win32_chat_controls *controls, HINSTANCE instance);
void xui_win32_chat_clear_transcript_selection(const xui_win32_chat_controls *controls);
bool xui_win32_chat_inspector_create(xui_win32_chat_controls *controls, HWND owner, HINSTANCE instance,
    xui_chat_error *error);
bool xui_win32_chat_controls_set_font(xui_win32_chat_controls *controls, UINT dpi, bool workspace);
bool xui_win32_chat_controls_set_theme(xui_win32_chat_controls *controls, HWND owner, xui_ui *ui,
    const codua_chat_view *view, codua_chat_theme theme,
    const xui_win32_palette *overrides, xui_chat_error *error);
void xui_win32_chat_controls_layout(const xui_win32_chat_controls *controls, xui_ui *ui,
    const codua_chat_view *view, UINT dpi, xui_win32_inspector_page panel);
bool xui_win32_chat_controls_paint(const xui_win32_chat_controls *controls, const DRAWITEMSTRUCT *item);
LRESULT xui_win32_chat_hit_test(HWND window, const xui_ui *ui, const codua_chat_view *view, LPARAM position);
bool xui_win32_chat_splitter_message(HWND window, xui_ui *ui, codua_chat_view *view,
    UINT message, WPARAM wparam, LPARAM position, bool *layout_changed);

#ifdef __cplusplus
}
#endif
#endif
