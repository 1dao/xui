#include "lua_xui_host.h"

#include "d3d11_renderer.h"
#include "utils.h"
#include "win32.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const wchar_t window_class[] = L"xui.lua.window";
static SRWLOCK class_lock = SRWLOCK_INIT;

struct xui_lua_host {
    HWND hwnd;
    HINSTANCE instance;
    xui_ui *ui;
    xui_win32_surface *surface;
    xui_win32_input *input;
    HRESULT render_status;
};

static unsigned dispatch_input(void *context, const xui_input_event *event)
{
    xui_lua_host *window = context;
    const unsigned flags = xui_dispatch_input(window->ui, event);
    if (flags & XUI_INPUT_REDRAW) InvalidateRect(window->hwnd, NULL, FALSE);
    return flags;
}

static void resize_layout(xui_lua_host *window)
{
    xui_d3d11_viewport viewport;
    if (xui_d3d11_window_viewport(window->hwnd, &viewport))
        xui_resize(window->ui, viewport.logical_width, viewport.logical_height);
    if (window->hwnd) {
        const UINT dpi = GetDpiForWindow(window->hwnd);
        for (HWND edit = GetWindow(window->hwnd, GW_CHILD); edit; edit = GetWindow(edit, GW_HWNDNEXT))
            xui_win32_sync_slot(edit, window->ui, (xui_widget_id)GetDlgCtrlID(edit), dpi);
    }
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        const CREATESTRUCTW *create = (const CREATESTRUCTW *)lparam;
        xui_lua_host *window = create->lpCreateParams;
        window->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)window);
    }
    xui_lua_host *window = (xui_lua_host *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!window) return DefWindowProcW(hwnd, message, wparam, lparam);
    LRESULT result;
    if (xui_win32_input_message(window->input, hwnd, message, wparam, lparam, false,
        dispatch_input, window, &result)) return result;
    switch (message) {
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        window->hwnd = NULL;
        break;
    case WM_SIZE:
        resize_layout(window);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_DPICHANGED: {
        const RECT *bounds = (const RECT *)lparam;
        SetWindowPos(hwnd, NULL, bounds->left, bounds->top, bounds->right - bounds->left,
            bounds->bottom - bounds->top, SWP_NOZORDER | SWP_NOACTIVATE);
        resize_layout(window);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        if (window->surface && SUCCEEDED(window->render_status))
            window->render_status = xui_win32_surface_draw(window->surface, hwnd, window->ui);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void xui_lua_host_destroy(xui_lua_host *window)
{
    if (!window) return;
    if (window->hwnd) DestroyWindow(window->hwnd);
    AcquireSRWLockExclusive(&class_lock);
    if (window->instance) UnregisterClassW(window_class, window->instance);
    ReleaseSRWLockExclusive(&class_lock);
    xui_win32_input_destroy(window->input);
    xui_win32_surface_destroy(window->surface);
    free(window);
}

static HWND create_window(xui_lua_host *window, int width, int height, const wchar_t *title)
{
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        window_class, &window->instance)) return NULL;
    WNDCLASSW info = {0};
    info.hInstance = window->instance;
    info.lpszClassName = window_class;
    info.lpfnWndProc = window_proc;
    info.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    HWND hwnd = NULL;
    AcquireSRWLockExclusive(&class_lock);
    if (RegisterClassW(&info) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        const DPI_AWARENESS_CONTEXT previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const UINT dpi = GetDpiForSystem();
        RECT bounds = {0, 0, MulDiv(width, dpi, 96), MulDiv(height, dpi, 96)};
        const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        if (AdjustWindowRectExForDpi(&bounds, style, FALSE, 0, dpi))
            hwnd = CreateWindowExW(0, window_class, title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                bounds.right - bounds.left, bounds.bottom - bounds.top, NULL, NULL, window->instance, window);
        if (previous) SetThreadDpiAwarenessContext(previous);
    }
    ReleaseSRWLockExclusive(&class_lock);
    return hwnd;
}

xui_lua_host *xui_lua_host_create(xui_ui *ui, int width, int height, const char *title)
{
    wchar_t *wide_title = xui_utf8_to_utf16_alloc(title, strlen(title));
    if (!wide_title) return NULL;
    xui_lua_host *window = calloc(1, sizeof(*window));
    if (!window) { free(wide_title); return NULL; }
    window->ui = ui;
    window->input = xui_win32_input_create();
    const HWND hwnd = window->input ? create_window(window, width, height, wide_title) : NULL;
    free(wide_title);
    if (!hwnd || FAILED(xui_win32_surface_create(hwnd, &window->surface))) {
        xui_lua_host_destroy(window);
        return NULL;
    }
    resize_layout(window);
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_SHOWWINDOW);
    return window;
}

bool xui_lua_host_closed(const xui_lua_host *window) { return !window || !window->hwnd; }

void xui_lua_host_redraw(xui_lua_host *window)
{
    if (window->hwnd) InvalidateRect(window->hwnd, NULL, FALSE);
}

bool xui_lua_host_step(xui_lua_host *window, char *error, size_t capacity)
{
    if (window->hwnd) xui_win32_step_messages(window->hwnd, NULL, NULL, NULL);
    if (SUCCEEDED(window->render_status)) return true;
    snprintf(error, capacity, "Could not render xui (0x%08lX)", (unsigned long)window->render_status);
    return false;
}

static wchar_t *native_edit_text(const char *text, bool multiline)
{
    if (!multiline)
        return strpbrk(text, "\r\n") ? NULL : xui_utf8_to_utf16_alloc(text, strlen(text));
    const size_t size = strlen(text);
    if (size > (SIZE_MAX - 1) / 2) return NULL;
    char *normalized = malloc(size * 2 + 1);
    if (!normalized) return NULL;
    size_t length = 0;
    for (size_t i = 0; i < size; ++i) {
        if (text[i] == '\r' || text[i] == '\n') {
            normalized[length++] = '\r';
            normalized[length++] = '\n';
            if (text[i] == '\r' && text[i + 1] == '\n') ++i;
        } else {
            normalized[length++] = text[i];
        }
    }
    wchar_t *wide = xui_utf8_to_utf16_alloc(normalized, length);
    free(normalized);
    return wide;
}

bool xui_lua_host_attach_edit(xui_lua_host *window, xui_widget_id slot, const char *text, xui_lua_edit_mode mode)
{
    if (GetDlgItem(window->hwnd, (int)slot)) return false;
    wchar_t *wide = native_edit_text(text, mode != XUI_EDIT_SINGLE_LINE);
    if (!wide) return false;
    const DPI_AWARENESS_CONTEXT previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    DWORD style = WS_CHILD | WS_TABSTOP;
    style |= mode == XUI_EDIT_SINGLE_LINE ? ES_AUTOHSCROLL : ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL;
    if (mode == XUI_EDIT_READ_ONLY) style |= ES_READONLY;
    HWND edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", wide, style,
        0, 0, 0, 0, window->hwnd, (HMENU)(INT_PTR)slot, window->instance, NULL);
    if (previous) SetThreadDpiAwarenessContext(previous);
    free(wide);
    if (!edit) return false;
    SendMessageW(edit, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), FALSE);
    if (mode != XUI_EDIT_SINGLE_LINE) SendMessageW(edit, EM_SETLIMITTEXT, 0, 0);
    if (!xui_win32_sync_slot(edit, window->ui, slot, GetDpiForWindow(window->hwnd))) {
        DestroyWindow(edit);
        return false;
    }
    return true;
}

char *xui_lua_host_get_edit_text(xui_lua_host *window, xui_widget_id slot)
{
    const HWND edit = GetDlgItem(window->hwnd, (int)slot);
    if (!edit) return NULL;
    wchar_t *wide = xui_win32_read_control_text(edit);
    if (!wide) return NULL;
    char *text = xui_utf16_to_utf8_alloc(wide, wcslen(wide));
    free(wide);
    if (text) {
        char *out = text;
        for (const char *in = text; *in; ++in) {
            if (*in != '\r' || in[1] != '\n') *out++ = *in;
        }
        *out = '\0';
    }
    return text;
}

bool xui_lua_host_set_edit_text(xui_lua_host *window, xui_widget_id slot, const char *text)
{
    const HWND edit = GetDlgItem(window->hwnd, (int)slot);
    if (!edit) return false;
    const LONG style = GetWindowLongW(edit, GWL_STYLE);
    wchar_t *wide = native_edit_text(text, (style & ES_MULTILINE) != 0);
    if (!wide) return false;
    const bool changed = SetWindowTextW(edit, wide) != FALSE;
    free(wide);
    if (changed && (style & ES_MULTILINE) && (style & ES_READONLY)) {
        const int end = GetWindowTextLengthW(edit);
        SendMessageW(edit, EM_SETSEL, (WPARAM)end, (LPARAM)end);
        SendMessageW(edit, EM_SCROLLCARET, 0, 0);
    }
    return changed;
}
