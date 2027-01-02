#include "xui_host.h"

#include "d3d11_renderer.h"
#include "ui.inl"
#include "utils.h"
#include "win32.h"

#include <commctrl.h>
#include <ole2.h>
#include <richedit.h>
#include <tom.h>
#include <shellapi.h>
#include <windowsx.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const wchar_t window_class[] = L"xui.lua.window";
static SRWLOCK class_lock = SRWLOCK_INIT;

typedef struct window_win32_splitter {
    struct window_win32_splitter *next;
    xui_widget_id divider;
    xui_splitter *state;
    xui_window_splitter_drag drag;
    void *context;
} window_win32_splitter;

typedef struct {
    IDropTarget base;
    LONG refs;
    xui_window_host *host;
    bool has_files;
} window_drop_target;

struct xui_window_host {
    HMODULE rich_module;
    HWND hwnd;
    bool defer_close, close_requested;
    HWND choice_popup;
    HINSTANCE instance;
    xui_ui *ui;
    xui_win32_surface *surface;
    xui_win32_input *input;
    HRESULT render_status;
    HFONT edit_font;
    UINT edit_font_dpi;
    RECT limits;
    xui_window_control_event control_event;
    xui_window_shortcut_event shortcut_event;
    xui_window_layout_update layout_update;
    xui_window_context_menu context_menu;
    xui_window_file_drag file_drag;
    xui_window_file_drop file_drop;
    window_drop_target *drop_target;
    xui_window_title_bar title_bar;
    window_win32_splitter *splitters;
    void *control_context;
};

static xui_point file_drop_point(HWND hwnd, POINT point)
{
    const UINT dpi = GetDpiForWindow(hwnd);
    const float scale = dpi ? dpi / 96.0f : 1.0f;
    return (xui_point){point.x / scale, point.y / scale};
}

static bool deliver_file_drop(xui_window_host *host, HDROP files, xui_point point)
{
    bool delivered = false;
    const UINT count = DragQueryFileW(files, UINT_MAX, NULL, 0);
    for (UINT i = 0; i < count && i < 64; ++i) {
        const UINT length = DragQueryFileW(files, i, NULL, 0);
        if (!length || length >= 32768) continue;
        wchar_t *wide = malloc((length + 1) * sizeof(*wide));
        if (!wide) break;
        char *path = DragQueryFileW(files, i, wide, length + 1) == length
            ? xui_utf16_to_utf8_alloc(wide, length) : NULL;
        free(wide);
        if (path) {
            host->file_drop(host->control_context, point, path);
            free(path);
            delivered = true;
        }
    }
    return delivered;
}

static ULONG STDMETHODCALLTYPE drop_target_retain(IDropTarget *target)
{
    return InterlockedIncrement(&((window_drop_target *)target)->refs);
}

static ULONG STDMETHODCALLTYPE drop_target_release(IDropTarget *target)
{
    const ULONG refs = InterlockedDecrement(&((window_drop_target *)target)->refs);
    if (!refs) free(target);
    return refs;
}

static HRESULT STDMETHODCALLTYPE drop_target_query(IDropTarget *target, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = NULL;
    if (!IsEqualIID(iid, &IID_IUnknown) && !IsEqualIID(iid, &IID_IDropTarget)) return E_NOINTERFACE;
    *out = target;
    drop_target_retain(target);
    return S_OK;
}

static bool drop_target_point(window_drop_target *target, POINTL screen, DWORD effect, xui_point *point)
{
    xui_window_host *host = target->host;
    if (!host) return false;
    POINT client = {screen.x, screen.y};
    const bool active = target->has_files && (effect & DROPEFFECT_COPY) && ScreenToClient(host->hwnd, &client);
    *point = active ? file_drop_point(host->hwnd, client) : (xui_point){0};
    return host->file_drag(host->control_context, *point, active);
}

static HRESULT STDMETHODCALLTYPE drop_target_over(IDropTarget *object, DWORD keys, POINTL screen, DWORD *effect)
{
    (void)keys;
    xui_point point;
    *effect = drop_target_point((window_drop_target *)object, screen, *effect, &point)
        ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    return S_OK;
}

static FORMATETC file_drop_format(void)
{
    return (FORMATETC){CF_HDROP, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
}

static HRESULT STDMETHODCALLTYPE drop_target_enter(IDropTarget *object, IDataObject *data,
    DWORD keys, POINTL screen, DWORD *effect)
{
    window_drop_target *target = (window_drop_target *)object;
    FORMATETC format = file_drop_format();
    target->has_files = data && data->lpVtbl->QueryGetData(data, &format) == S_OK;
    return drop_target_over(object, keys, screen, effect);
}

static HRESULT STDMETHODCALLTYPE drop_target_leave(IDropTarget *object)
{
    window_drop_target *target = (window_drop_target *)object;
    target->has_files = false;
    if (target->host) target->host->file_drag(target->host->control_context, (xui_point){0}, false);
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE drop_target_drop(IDropTarget *object, IDataObject *data,
    DWORD keys, POINTL screen, DWORD *effect)
{
    (void)keys;
    window_drop_target *target = (window_drop_target *)object;
    xui_point point;
    bool delivered = false;
    if (data && drop_target_point(target, screen, *effect, &point)) {
        FORMATETC format = file_drop_format();
        STGMEDIUM medium = {0};
        if (SUCCEEDED(data->lpVtbl->GetData(data, &format, &medium))) {
            if (medium.tymed == TYMED_HGLOBAL && medium.hGlobal && target->host)
                delivered = deliver_file_drop(target->host, (HDROP)medium.hGlobal, point);
            ReleaseStgMedium(&medium);
        }
    }
    drop_target_leave(object);
    *effect = delivered ? DROPEFFECT_COPY : DROPEFFECT_NONE;
    return S_OK;
}

static IDropTargetVtbl file_drop_vtable = {
    drop_target_query, drop_target_retain, drop_target_release, drop_target_enter,
    drop_target_over, drop_target_leave, drop_target_drop
};

static void revoke_file_drop(xui_window_host *window)
{
    if (!window->drop_target) return;
    window_drop_target *target = window->drop_target;
    window->drop_target = NULL;
    target->host = NULL;
    RevokeDragDrop(window->hwnd);
    drop_target_release(&target->base);
    OleUninitialize();
}

bool _xui_window_host_set_file_drop(xui_window_host *window, xui_window_file_drag drag,
    xui_window_file_drop drop)
{
    if (!drag) {
        revoke_file_drop(window);
        DragAcceptFiles(window->hwnd, FALSE);
    } else if (!window->file_drag && SUCCEEDED(OleInitialize(NULL))) {
        window_drop_target *target = calloc(1, sizeof(*target));
        if (target) {
            target->base.lpVtbl = &file_drop_vtable;
            target->refs = 1;
            target->host = window;
            if (SUCCEEDED(RegisterDragDrop(window->hwnd, &target->base))) window->drop_target = target;
            else drop_target_release(&target->base);
        }
        if (!window->drop_target) OleUninitialize();
    }
    window->file_drag = drag;
    window->file_drop = drop;
    if (drag && !window->drop_target) DragAcceptFiles(window->hwnd, TRUE);
    return true;
}

typedef struct {
    xui_window_host *window;
    xui_edit_mode mode;
    COLORREF background, text;
    bool composing, rich, track_pointer, hovering;
    UINT pointer_message;
    POINTL pointer_point;
    wchar_t *composition_start;
    wchar_t *placeholder;
    xui_win32_edit_scrollbar *scrollbar;
} window_edit;

static void report_edit(const window_edit *state, HWND edit, bool submit)
{
    state->window->control_event(state->window->control_context, (xui_widget_id)GetDlgCtrlID(edit), submit);
}

static LRESULT CALLBACK edit_proc(HWND edit, UINT message, WPARAM wparam, LPARAM lparam,
    UINT_PTR id, DWORD_PTR context)
{
    window_edit *state = (window_edit *)context;
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(edit, edit_proc, id);
        xui_win32_edit_scrollbar_destroy(state->scrollbar);
        const LRESULT result = DefSubclassProc(edit, message, wparam, lparam);
        free(state->composition_start);
        free(state->placeholder);
        free(state);
        return result;
    }
    if (state->track_pointer && !state->composing) {
        if (message == WM_MOUSEMOVE && !(wparam & MK_LBUTTON)) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_HOVER | TME_LEAVE, edit, 550};
            TrackMouseEvent(&track);
        }
        if (message == WM_LBUTTONDOWN && (wparam & MK_CONTROL)) {
            SetFocus(edit);
            state->pointer_message = message;
            state->pointer_point = (POINTL){GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            return 0;
        }
        if (state->pointer_message != WM_LBUTTONDOWN) {
            if (message == WM_MOUSEHOVER) {
                state->pointer_message = message;
                state->hovering = true;
                state->pointer_point = (POINTL){GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            } else if (state->hovering && (message == WM_MOUSEMOVE || message == WM_MOUSELEAVE ||
                message == WM_MOUSEWHEEL || message == WM_KILLFOCUS || message == WM_KEYDOWN)) {
                state->hovering = false;
                state->pointer_message = WM_MOUSELEAVE;
            }
        }
    }
    if (state->rich && message == WM_PASTE)
        return DefSubclassProc(edit, EM_PASTESPECIAL, CF_UNICODETEXT, 0);
    if (message == WM_IME_STARTCOMPOSITION && !state->composing) {
        state->composing = true;
        state->composition_start = xui_win32_read_control_text(edit);
    }
    const LRESULT result = DefSubclassProc(edit, message, wparam, lparam);
    if ((message == WM_IME_ENDCOMPOSITION || message == WM_KILLFOCUS) && state->composing) {
        state->composing = false;
        wchar_t *text = xui_win32_read_control_text(edit);
        if (text && (!state->composition_start || wcscmp(text, state->composition_start) != 0))
            report_edit(state, edit, false);
        free(text);
        free(state->composition_start);
        state->composition_start = NULL;
    }
    return result;
}

static window_edit *edit_state(HWND edit)
{
    DWORD_PTR state;
    return edit && GetWindowSubclass(edit, edit_proc, 0, &state) ? (window_edit *)state : NULL;
}

HWND _xui_window_host_win32_edit(xui_window_host *host, xui_widget_id slot)
{
    const HWND edit = GetDlgItem(host->hwnd, (int)slot);
    return edit_state(edit) ? edit : NULL;
}

xui_texture _xui_window_host_win32_create_texture(xui_window_host *host, const void *rgba, size_t length,
    uint32_t width, uint32_t height, uint32_t pitch)
{
    xui_texture texture;
    return SUCCEEDED(xui_win32_surface_create_texture(host->surface, rgba, length, width, height, pitch, &texture))
        ? texture : NULL;
}

static bool filter_key(void *context, const MSG *message)
{
    xui_window_host *window = context;
    if ((message->message != WM_KEYDOWN && message->message != WM_SYSKEYDOWN) ||
        message->wParam == VK_PROCESSKEY || GetFocus() != message->hwnd ||
        !IsWindowEnabled(message->hwnd)) return false;
    const window_edit *state = edit_state(message->hwnd);
    if (state && state->composing) return false;
    if (message->hwnd != window->hwnd && !IsChild(window->hwnd, message->hwnd)) return false;
    xui_input_event key;
    if (!xui_win32_key_event(message->message, message->wParam, message->lParam, &key)) return false;
    const xui_widget_id slot = state ? (xui_widget_id)GetDlgCtrlID(message->hwnd) : XUI_INVALID_WIDGET;
    if (window->shortcut_event(window->control_context, &key, slot)) return true;
    if (key.data.key.code != XUI_KEY_ENTER || key.modifiers || !state || state->mode != XUI_EDIT_SINGLE_LINE)
        return false;
    if (!key.data.key.repeat) report_edit(state, message->hwnd, true);
    return true;
}

static DPI_AWARENESS_CONTEXT enter_dpi_context(void)
{
    return SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

static void leave_dpi_context(DPI_AWARENESS_CONTEXT previous)
{
    if (previous) SetThreadDpiAwarenessContext(previous);
}

static unsigned dispatch_input(void *context, const xui_input_event *event)
{
    xui_window_host *window = context;
    const unsigned flags = xui_dispatch_input(window->ui, event);
    if (flags & XUI_INPUT_LAYOUT) _xui_window_host_sync_controls(window);
    if (flags & XUI_INPUT_REDRAW) InvalidateRect(window->hwnd, NULL, FALSE);
    return flags;
}

void *_xui_host_native(xui_window_host *host, xui_widget_id id)
{
    return id == XUI_ROOT ? host->hwnd : GetDlgItem(host->hwnd, (int)id);
}

bool _xui_host_limits(xui_window_host *host, int w, int h, int mw, int mh)
{
    host->limits = (RECT){w, h, mw, mh};
    return true;
}

bool _xui_host_icon(xui_window_host *host, void *icon)
{
    SendMessageW(host->hwnd, WM_SETICON, ICON_BIG, (LPARAM)icon);
    SendMessageW(host->hwnd, WM_SETICON, ICON_SMALL, (LPARAM)icon);
    return true;
}

typedef struct {
    wchar_t family[LF_FACESIZE];
    float size;
    HFONT handle;
    UINT dpi;
} control_font;

static LRESULT CALLBACK font_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data)
{
    if (msg != WM_NCDESTROY) return DefSubclassProc(hwnd, msg, wp, lp);
    control_font *font = (control_font *)data;
    RemoveWindowSubclass(hwnd, font_proc, id);
    LRESULT result = DefSubclassProc(hwnd, msg, wp, lp);
    DeleteObject(font->handle);
    free(font);
    return result;
}

static bool apply_font(HWND hwnd, control_font *font, UINT dpi)
{
    if (!dpi || font->size > 4096) return false;
    if (font->dpi != dpi) {
        HFONT handle = CreateFontW(-(int)fmaxf(1, roundf(font->size * dpi / 96)), 0, 0, 0, FW_NORMAL,
            FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, DEFAULT_PITCH, font->family);
        if (!handle) return false;
        HFONT old = font->handle;
        font->handle = handle;
        font->dpi = dpi;
        SendMessageW(hwnd, WM_SETFONT, (WPARAM)handle, TRUE);
        if (old) DeleteObject(old);
    }
    return true;
}

static bool install_font(HWND hwnd, control_font next)
{
    next.handle = NULL;
    next.dpi = 0;
    DWORD_PTR data = 0;
    GetWindowSubclass(hwnd, font_proc, 0, &data);
    control_font *font = data ? (control_font *)data : calloc(1, sizeof(*font));
    if (!font) return false;
    if (!SetWindowSubclass(hwnd, font_proc, 0, (DWORD_PTR)font) ||
        !apply_font(hwnd, &next, GetDpiForWindow(hwnd))) {
        if (!data) { RemoveWindowSubclass(hwnd, font_proc, 0); free(font); }
        return false;
    }
    if (font->handle) DeleteObject(font->handle);
    *font = next;
    return true;
}

bool _xui_host_font(xui_window_host *host, xui_widget_id id, const char *family, float size)
{
    HWND hwnd = GetDlgItem(host->hwnd, (int)id);
    control_font next = {.size = size};
    return hwnd && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, family && *family ? family : "Segoe UI",
        -1, next.family, LF_FACESIZE) && install_font(hwnd, next);
}

bool _xui_host_checkbox_colors(xui_window_host *host, xui_widget_id id, xui_color background, xui_color text)
{
    widget *item = &host->ui->widgets[id];
    item->native_background = background;
    item->native_text = text;
    HWND hwnd = GetDlgItem(host->hwnd, (int)id);
    if (hwnd) InvalidateRect(hwnd, NULL, TRUE);
    return hwnd != NULL;
}

static bool sync_control(xui_window_host *window, HWND control, UINT dpi)
{
    DWORD_PTR data = 0;
    if (GetWindowSubclass(control, font_proc, 0, &data)) apply_font(control, (control_font *)data, dpi);
    else if (window->edit_font && (HFONT)SendMessageW(control, WM_GETFONT, 0, 0) != window->edit_font)
        SendMessageW(control, WM_SETFONT, (WPARAM)window->edit_font, TRUE);
    const window_edit *edit = edit_state(control);
    if (edit) {
        const int margin = MulDiv(8, dpi, 96);
        const int gutter = xui_win32_edit_scrollbar_window(edit->scrollbar) ? MulDiv(XUI_SCROLLBAR_GUTTER, dpi, 96) : 0;
        SendMessageW(control, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(margin, margin + gutter));
    }
    const xui_widget_id slot = (xui_widget_id)GetDlgCtrlID(control);
    EnableWindow(control, xui_is_enabled(window->ui, slot));
    COMBOBOXINFO combo = {.cbSize = sizeof(combo)};
    if (dpi && GetComboBoxInfo(control, &combo)) {
        xui_rect bounds;
        if (xui_get_visible_bounds(window->ui, slot, &bounds)) {
            const int pixels = MulDiv(26, dpi, 96);
            if (SendMessageW(control, CB_GETITEMHEIGHT, 0, 0) != pixels)
                SendMessageW(control, CB_SETITEMHEIGHT, 0, pixels);
            const LRESULT count = SendMessageW(control, CB_GETCOUNT, 0, 0);
            const LRESULT row_height = SendMessageW(control, CB_GETITEMHEIGHT, 0, 0);
            if (count > 0 && row_height > 0) {
                /* Win32 uses the requested height for both the field and its separate popup. */
                const LRESULT rows = count < 8 ? count : 8;
                bounds.height += (row_height * rows + 4) * 96.0f / dpi;
            }
            return xui_win32_place_control(control, bounds, dpi, true);
        }
    }
    const bool synced = xui_win32_sync_slot(control, window->ui, slot, dpi);
    if (synced && edit && edit->scrollbar) xui_win32_edit_scrollbar_layout(edit->scrollbar);
    return synced;
}

void _xui_window_host_sync_controls(xui_window_host *window)
{
    /* Layout coordinates are scaled to physical pixels in sync_control. */
    const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    const UINT dpi = GetDpiForWindow(window->hwnd);
    for (HWND control = GetWindow(window->hwnd, GW_CHILD); control; control = GetWindow(control, GW_HWNDNEXT))
        sync_control(window, control, dpi);
    const HWND focused = GetFocus();
    if (focused && GetParent(focused) == window->hwnd &&
        (!IsWindowVisible(focused) || !IsWindowEnabled(focused))) SetFocus(window->hwnd);
    for (window_win32_splitter *item = window->splitters; item; item = item->next) {
        xui_rect bounds;
        if (item->state->dragging && (!xui_is_enabled(window->ui, item->divider) ||
            !xui_get_visible_bounds(window->ui, item->divider, &bounds)))
            xui_win32_splitter_cancel(window->hwnd, item->state);
    }
    leave_dpi_context(previous);
}

static void resize_layout(xui_window_host *window)
{
    xui_d3d11_viewport viewport;
    if (!xui_d3d11_window_viewport(window->hwnd, &viewport)) return;
    xui_resize(window->ui, viewport.logical_width, viewport.logical_height);
    window->layout_update(window->control_context);
    HFONT previous_font = NULL;
    if (window->edit_font_dpi != viewport.dpi) {
        HFONT font = CreateFontW(-MulDiv(14, viewport.dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        if (font) {
            previous_font = window->edit_font;
            window->edit_font = font;
            window->edit_font_dpi = viewport.dpi;
        }
    }
    _xui_window_host_sync_controls(window);
    if (previous_font) DeleteObject(previous_font);
}

static void update_title_bar(xui_window_host *window)
{
    if (window->title_bar.drag == XUI_ROOT || IsIconic(window->hwnd)) return;
    const xui_widget_id button = window->title_bar.maximize;
    const char *glyph = IsZoomed(window->hwnd) ? "❐" : "□";
    const char *current = xui_get_text(window->ui, button);
    if (!current || strcmp(current, glyph) != 0) xui_set_text(window->ui, button, glyph);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        const CREATESTRUCTW *create = (const CREATESTRUCTW *)lparam;
        xui_window_host *window = create->lpCreateParams;
        window->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)window);
    }
    xui_window_host *window = (xui_window_host *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!window) return DefWindowProcW(hwnd, message, wparam, lparam);
    for (window_win32_splitter *item = window->splitters; item; item = item->next) {
        xui_rect bounds = {0};
        if (message == WM_SETCURSOR || message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
            if (!xui_is_enabled(window->ui, item->divider) ||
                !xui_get_visible_bounds(window->ui, item->divider, &bounds)) continue;
        } else if (!item->state->dragging) continue;
        if (xui_win32_splitter_message(hwnd, item->state, bounds, message, wparam, lparam,
                item->drag, item->context)) return message == WM_SETCURSOR ? TRUE : 0;
    }
    LRESULT result;
    if (xui_win32_input_message(window->input, hwnd, message, wparam, lparam, false,
        dispatch_input, window, &result)) return result;
    switch (message) {
    case WM_GETMINMAXINFO: {
        const RECT limits = window->limits;
        MINMAXINFO *info = (MINMAXINFO *)lparam;
        UINT dpi = GetDpiForWindow(hwnd);
        RECT frame = {0};
        AdjustWindowRectExForDpi(&frame, (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE), FALSE,
            (DWORD)GetWindowLongPtrW(hwnd, GWL_EXSTYLE), dpi);
        int dx = frame.right - frame.left, dy = frame.bottom - frame.top;
        if (limits.left) info->ptMinTrackSize.x = dx + MulDiv(limits.left, dpi, 96);
        if (limits.top) info->ptMinTrackSize.y = dy + MulDiv(limits.top, dpi, 96);
        if (limits.right) info->ptMaxTrackSize.x = dx + MulDiv(limits.right, dpi, 96);
        if (limits.bottom) info->ptMaxTrackSize.y = dy + MulDiv(limits.bottom, dpi, 96);
        return 0;
    }
    case WM_DROPFILES: {
        const HDROP files = (HDROP)wparam;
        POINT client;
        if (window->file_drag && DragQueryPoint(files, &client)) {
            const xui_point point = file_drop_point(hwnd, client);
            if (window->file_drag(window->control_context, point, true))
                deliver_file_drop(window, files, point);
            window->file_drag(window->control_context, point, false);
        }
        DragFinish(files);
        return 0;
    }
    case WM_CLOSE:
        if (!window->defer_close) break;
        window->close_requested = true;
        return 0;
    case WM_DESTROY:
        revoke_file_drop(window);
        break;
    case WM_NCCALCSIZE:
        if (window->title_bar.drag == XUI_ROOT) break;
        if (IsZoomed(hwnd)) {
            RECT *area = wparam ? &((NCCALCSIZE_PARAMS *)lparam)->rgrc[0] : (RECT *)lparam;
            MONITORINFO monitor = {.cbSize = sizeof(monitor)};
            if (GetMonitorInfoW(MonitorFromRect(area, MONITOR_DEFAULTTONEAREST), &monitor)) *area = monitor.rcWork;
        }
        return 0;
    case WM_NCHITTEST: {
        if (window->title_bar.drag == XUI_ROOT) break;
        xui_rect drag = {0};
        xui_get_visible_bounds(window->ui, window->title_bar.drag, &drag);
        return xui_win32_frame_hit_test(hwnd, lparam, 6, drag, NULL, 0);
    }
    case WM_CONTEXTMENU: {
        if ((HWND)wparam != hwnd || lparam == -1) break;
        POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
        const UINT dpi = GetDpiForWindow(hwnd);
        if (dpi && ScreenToClient(hwnd, &point))
            window->context_menu(window->control_context, (xui_point){point.x * 96.0f / dpi, point.y * 96.0f / dpi});
        return 0;
    }
    case WM_COMMAND: {
        const HWND control = (HWND)lparam;
        if (!control || GetParent(control) != hwnd) break;
        const unsigned code = HIWORD(wparam);
        if (code == EN_CHANGE) {
            const window_edit *state = edit_state(control);
            if (state && state->mode != XUI_EDIT_READ_ONLY && !state->composing) report_edit(state, control, false);
        } else if (code == BN_CLICKED || code == CBN_SELCHANGE) {
            window->control_event(window->control_context, (xui_widget_id)GetDlgCtrlID(control), false);
        } else if (code == CBN_DROPDOWN) {
            COMBOBOXINFO info = {.cbSize = sizeof(info)};
            if (GetComboBoxInfo(control, &info)) window->choice_popup = info.hwndList;
        } else if (code == CBN_CLOSEUP) {
            window->choice_popup = NULL;
        }
        break;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        const HDC dc = (HDC)wparam;
        const window_edit *state = edit_state((HWND)lparam);
        xui_color fill = _xui_native_background(window->ui, (xui_color){0}), ink = window->ui->theme.tree.text;
        xui_widget_id slot = (xui_widget_id)GetDlgCtrlID((HWND)lparam);
        if (!state && slot < window->ui->count) {
            const widget *item = &window->ui->widgets[slot];
            if (item->native_text.a) ink = item->native_text;
            if (item->native_background.a) fill = item->native_background;
            else for (xui_widget_id parent = item->parent; parent != NONE; parent = window->ui->widgets[parent].parent) {
                xui_color color = window->ui->widgets[parent].color;
                if (color.a == 255) { fill = color; break; }
            }
        }
        const COLORREF background = state ? state->background : xui_win32_color(fill);
        SetTextColor(dc, state ? state->text : xui_win32_color(ink));
        SetBkColor(dc, background);
        SetDCBrushColor(dc, background);
        return (LRESULT)GetStockObject(DC_BRUSH);
    }
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        window->hwnd = NULL;
        break;
    case WM_SIZE:
        resize_layout(window);
        update_title_bar(window);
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

void _xui_window_host_destroy(xui_window_host *window)
{
    if (!window) return;
    const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    if (window->hwnd) DestroyWindow(window->hwnd);
    leave_dpi_context(previous);
    AcquireSRWLockExclusive(&class_lock);
    if (window->instance) UnregisterClassW(window_class, window->instance);
    ReleaseSRWLockExclusive(&class_lock);
    xui_win32_input_destroy(window->input);
    xui_win32_surface_destroy(window->surface);
    if (window->edit_font) DeleteObject(window->edit_font);
    while (window->splitters) {
        window_win32_splitter *item = window->splitters;
        window->splitters = item->next;
        free(item);
    }
    if (window->rich_module) FreeLibrary(window->rich_module);
    free(window);
}

static HWND create_window(xui_window_host *window, int width, int height, const wchar_t *title)
{
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        window_class, &window->instance)) return NULL;
    WNDCLASSW info = {0};
    info.style = CS_DBLCLKS;
    info.hInstance = window->instance;
    info.lpszClassName = window_class;
    info.lpfnWndProc = window_proc;
    info.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    HWND hwnd = NULL;
    AcquireSRWLockExclusive(&class_lock);
    if (RegisterClassW(&info) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        const UINT dpi = GetDpiForSystem();
        RECT bounds = {0, 0, MulDiv(width, dpi, 96), MulDiv(height, dpi, 96)};
        const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        if (AdjustWindowRectExForDpi(&bounds, style, FALSE, 0, dpi))
            hwnd = CreateWindowExW(0, window_class, title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                bounds.right - bounds.left, bounds.bottom - bounds.top, NULL, NULL, window->instance, window);
    }
    ReleaseSRWLockExclusive(&class_lock);
    return hwnd;
}

xui_window_host *_xui_window_host_create(xui_ui *ui, int width, int height, const char *title,
    xui_window_control_event control_event, xui_window_shortcut_event shortcut_event,
    xui_window_layout_update layout_update, xui_window_context_menu context_menu, void *context)
{
    wchar_t *wide_title = xui_utf8_to_utf16_alloc(title, strlen(title));
    if (!wide_title) return NULL;
    xui_window_host *window = calloc(1, sizeof(*window));
    if (!window) { free(wide_title); return NULL; }
    window->ui = ui;
    window->control_event = control_event;
    window->shortcut_event = shortcut_event;
    window->layout_update = layout_update;
    window->context_menu = context_menu;
    window->control_context = context;
    window->input = xui_win32_input_create();
    /* DXGI sizes and child window positions must use the same physical pixels. */
    const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    const HWND hwnd = window->input ? create_window(window, width, height, wide_title) : NULL;
    free(wide_title);
    if (!hwnd || FAILED(xui_win32_surface_create(hwnd, &window->surface))) {
        leave_dpi_context(previous);
        _xui_window_host_destroy(window);
        return NULL;
    }
    resize_layout(window);
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_SHOWWINDOW);
    leave_dpi_context(previous);
    return window;
}

void _xui_window_host_defer_close(xui_window_host *host, bool enabled)
{
    host->defer_close = enabled;
    if (!enabled) host->close_requested = false;
}

bool _xui_window_host_take_close(xui_window_host *host)
{
    bool requested = host->close_requested;
    host->close_requested = false;
    return requested;
}

bool _xui_window_host_closed(const xui_window_host *window) { return !window || !window->hwnd; }

static void minimize_window(void *context)
{
    xui_window_host *window = context;
    PostMessageW(window->hwnd, WM_SYSCOMMAND, SC_MINIMIZE, 0);
}

bool xui_window_get_placement(xui_window *window, xui_window_placement *out)
{
    HWND hwnd = (HWND)xui_window_native_handle(window);
    WINDOWPLACEMENT placement = {0};
    placement.length = sizeof(placement);
    if (!hwnd || !out) return false;
    const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    BOOL ok = GetWindowPlacement(hwnd, &placement);
    leave_dpi_context(previous);
    if (!ok) return false;
    RECT r = placement.rcNormalPosition;
    *out = (xui_window_placement){r.left, r.top, r.right - r.left, r.bottom - r.top,
        IsZoomed(hwnd) || (IsIconic(hwnd) && (placement.flags & WPF_RESTORETOMAXIMIZED))};
    return true;
}

bool xui_window_set_placement(xui_window *window, const xui_window_placement *frame)
{
    HWND hwnd = (HWND)xui_window_native_handle(window);
    if (!hwnd || !frame || frame->width <= 0 || frame->height <= 0 ||
        frame->x > INT_MAX - frame->width || frame->y > INT_MAX - frame->height) return false;
    WINDOWPLACEMENT placement = {0};
    placement.length = sizeof(placement);
    placement.showCmd = frame->maximized ? SW_SHOWMAXIMIZED : SW_SHOWNORMAL;
    /* SetWindowPlacement uses workspace coordinates and relocates disconnected displays. */
    placement.rcNormalPosition = (RECT){frame->x, frame->y, frame->x + frame->width, frame->y + frame->height};
    const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    BOOL ok = SetWindowPlacement(hwnd, &placement);
    leave_dpi_context(previous);
    return ok != 0;
}

static void toggle_maximized(void *context)
{
    xui_window_host *window = context;
    PostMessageW(window->hwnd, WM_SYSCOMMAND, IsZoomed(window->hwnd) ? SC_RESTORE : SC_MAXIMIZE, 0);
}

static void close_window(void *context)
{
    xui_window_host *window = context;
    PostMessageW(window->hwnd, WM_SYSCOMMAND, SC_CLOSE, 0);
}

bool _xui_window_host_set_title_bar(xui_window_host *window, const xui_window_title_bar *title_bar)
{
    if (window->title_bar.drag != XUI_ROOT) return false;
    const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    window->title_bar = *title_bar;
    const bool changed = SetWindowPos(window->hwnd, NULL, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED) != FALSE;
    if (changed) {
        xui_set_button_callback(window->ui, title_bar->minimize, minimize_window, window);
        xui_set_button_callback(window->ui, title_bar->maximize, toggle_maximized, window);
        xui_set_button_callback(window->ui, title_bar->close, close_window, window);
        update_title_bar(window);
        InvalidateRect(window->hwnd, NULL, FALSE);
    } else {
        window->title_bar = (xui_window_title_bar){0};
    }
    leave_dpi_context(previous);
    return changed;
}

xui_text_layout _xui_window_host_text_layout(xui_window_host *window)
{
    return xui_win32_surface_text_layout(window->surface);
}

void _xui_window_host_redraw(xui_window_host *window)
{
    if (window->hwnd) InvalidateRect(window->hwnd, NULL, FALSE);
}

bool _xui_window_host_set_frame_colors(xui_window_host *window, const xui_color *caption,
    const xui_color *text, const xui_color *border)
{
    return xui_win32_set_frame_colors(window->hwnd, caption, text, border);
}

bool _xui_window_host_step(xui_window_host *window, int wait_ms, char *error, size_t capacity)
{
    if (window->hwnd) {
        if (wait_ms > 0 && MsgWaitForMultipleObjectsEx(0, NULL, (DWORD)wait_ms,
            QS_ALLINPUT, MWMO_INPUTAVAILABLE) == WAIT_FAILED) {
            snprintf(error, capacity, "Could not wait for xui messages (%lu)", (unsigned long)GetLastError());
            return false;
        }
        const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
        xui_win32_step_messages(window->hwnd, window->choice_popup, filter_key, window);
        leave_dpi_context(previous);
    }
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

bool _xui_window_host_focus_edit(xui_window_host *window, xui_widget_id slot)
{
    const HWND edit = GetDlgItem(window->hwnd, (int)slot);
    if (!edit_state(edit) || !IsWindowEnabled(edit) || !IsWindowVisible(edit)) return false;
    SetFocus(edit);
    return GetFocus() == edit;
}

xui_widget_id _xui_window_host_focused_edit(xui_window_host *window)
{
    const HWND edit = GetFocus();
    return edit && GetParent(edit) == window->hwnd && edit_state(edit)
        ? (xui_widget_id)GetDlgCtrlID(edit) : XUI_INVALID_WIDGET;
}

void _xui_window_host_focus_canvas(xui_window_host *window)
{
    SetFocus(window->hwnd);
}

bool _xui_window_host_canvas_focused(xui_window_host *window)
{
    return GetFocus() == window->hwnd;
}

bool _xui_window_host_attach_splitter(xui_window_host *window, xui_widget_id divider,
    xui_splitter *state, xui_window_splitter_drag drag, void *context)
{
    window_win32_splitter *item = malloc(sizeof(*item));
    if (!item) return false;
    *item = (window_win32_splitter){window->splitters, divider, state, drag, context};
    window->splitters = item;
    return true;
}

void _xui_window_host_remove_splitter(xui_window_host *window, xui_widget_id divider)
{
    window_win32_splitter **entry = &window->splitters;
    while (*entry && (*entry)->divider != divider) entry = &(*entry)->next;
    if (!*entry) return;
    window_win32_splitter *item = *entry;
    *entry = item->next;
    xui_win32_splitter_cancel(window->hwnd, item->state);
    free(item);
}

bool _xui_window_host_edit_borderless(xui_window_host *host, xui_widget_id slot, bool borderless)
{
    (void)borderless;
    return _xui_window_host_win32_edit(host, slot) != NULL;
}

bool _xui_window_host_attach_edit(xui_window_host *window, xui_widget_id slot, const char *text, xui_edit_mode mode,
    const xui_edit_options *options)
{
    if (GetDlgItem(window->hwnd, (int)slot)) return false;
    wchar_t *wide = native_edit_text(text, mode != XUI_EDIT_SINGLE_LINE);
    if (!wide) return false;
    wchar_t *placeholder = NULL;
    if (options && options->placeholder && *options->placeholder) {
        placeholder = native_edit_text(options->placeholder, false);
        if (!placeholder) {
            free(wide);
            return false;
        }
    }
    const xui_edit_scrollbar scrollbar = options ? options->scrollbar : XUI_EDIT_SCROLLBAR_DEFAULT;
    const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    DWORD style = mode == XUI_EDIT_SINGLE_LINE ? ES_AUTOHSCROLL : ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN;
    if (mode != XUI_EDIT_SINGLE_LINE && scrollbar == XUI_EDIT_SCROLLBAR_DEFAULT) style |= WS_VSCROLL;
    if (mode == XUI_EDIT_READ_ONLY) style |= ES_READONLY;
    wchar_t name[32];
    swprintf(name, sizeof(name) / sizeof(*name), L"%zu", slot);
    const xui_win32_edit_spec spec = {.name = name, .text = wide, .style = style, .id = (UINT)slot,
        .placeholder = mode == XUI_EDIT_SINGLE_LINE ? placeholder : NULL};
    const bool rich = options && options->color_spans && mode == XUI_EDIT_MULTILINE;
    if (rich && !window->rich_module)
        window->rich_module = LoadLibraryExW(L"msftedit.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const HWND edit = rich ? (window->rich_module ? CreateWindowExW(0, L"RICHEDIT50W", wide,
        WS_CHILD | WS_TABSTOP | style, 0, 0, 0, 0, window->hwnd, (HMENU)(UINT_PTR)slot,
        window->instance, NULL) : NULL) : xui_win32_edit_create(window->hwnd, window->instance, (RECT){0}, &spec);
    free(wide);
    window_edit *state = edit ? calloc(1, sizeof(*state)) : NULL;
    if (!state || !SetWindowSubclass(edit, edit_proc, 0, (DWORD_PTR)state)) {
        free(state);
        free(placeholder);
        if (edit) DestroyWindow(edit);
        leave_dpi_context(previous);
        return false;
    }
    state->window = window;
    state->mode = mode;
    state->rich = rich;
    if (rich) SendMessageW(edit, EM_SETEVENTMASK, 0, ENM_CHANGE);
    const xui_tree_style tree = window->ui->theme.tree;
    const xui_color background = _xui_native_background(window->ui, (xui_color){0});
    state->background = xui_win32_color(background);
    state->text = xui_win32_color(tree.text);
    state->placeholder = placeholder;
    if (placeholder)
        xui_win32_edit_set_multiline_placeholder(edit, placeholder, (xui_color){145, 157, 173, 255}, 22);
    if (scrollbar == XUI_EDIT_SCROLLBAR_AUTO) {
        state->scrollbar = xui_win32_edit_scrollbar_create(edit, window->instance,
            (xui_win32_scrollbar_colors){background, tree.indicator, tree.hover});
    } else if (scrollbar == XUI_EDIT_SCROLLBAR_HIDDEN) {
        state->scrollbar = _xui_win32_edit_scrollbar_attach_wheel(edit);
    }
    if (rich) SendMessageW(edit, EM_EXLIMITTEXT, 0, INT_MAX);
    else if (mode != XUI_EDIT_SINGLE_LINE) SendMessageW(edit, EM_SETLIMITTEXT, 0, 0);
    const bool attached = (scrollbar == XUI_EDIT_SCROLLBAR_DEFAULT || state->scrollbar) &&
        sync_control(window, edit, GetDpiForWindow(window->hwnd));
    if (!attached) DestroyWindow(edit);
    leave_dpi_context(previous);
    return attached;
}

bool _xui_window_host_set_edit_colors(xui_window_host *window, xui_widget_id slot, xui_color background, xui_color text)
{
    const HWND edit = GetDlgItem(window->hwnd, (int)slot);
    window_edit *state = edit_state(edit);
    if (!state) return false;
    window->ui->widgets[slot].native_background = background;
    window->ui->widgets[slot].native_text = text;
    const xui_tree_style tree = window->ui->theme.tree;
    background = _xui_native_background(window->ui, background);
    state->background = xui_win32_color(background);
    state->text = xui_win32_color(text);
    if (state->rich) SendMessageW(edit, EM_SETBKGNDCOLOR, 0, state->background);
    xui_win32_edit_scrollbar_set_colors(state->scrollbar, (xui_win32_scrollbar_colors){background, tree.indicator, tree.hover});
    InvalidateRect(edit, NULL, TRUE);
    return true;
}

static bool paint_range(ITextDocument *doc, LONG first, LONG end, COLORREF color)
{
    ITextRange *range = NULL;
    ITextFont *font = NULL;
    if (FAILED(doc->lpVtbl->Range(doc, first, end, &range))) return false;
    bool ok = SUCCEEDED(range->lpVtbl->GetFont(range, &font));
    if (ok) {
        ok = SUCCEEDED(font->lpVtbl->SetForeColor(font, (LONG)color));
        font->lpVtbl->Release(font);
    }
    range->lpVtbl->Release(range);
    return ok;
}

static wchar_t *edit_value(HWND edit);

// Bulk formatting runs with TOM undo suspended. ST_KEEPUNDO retains both
// stacks when the text is unchanged, e.g. when changing the syntax palette.
static bool load_colors(HWND edit, COLORREF base, const xui_text_color_span *spans, size_t count, bool reload)
{
    wchar_t *text = edit_value(edit);
    if (!text) return false;
    size_t length = wcslen(text);
    COLORREF colors[256] = {base};
    size_t n = 1;
    for (size_t i = 0; i < count; ++i) {
        COLORREF c = xui_win32_color(spans[i].color);
        size_t k = 0;
        while (k < n && colors[k] != c) ++k;
        if (k == n) {
            if (n == 256) { free(text); return false; }
            colors[n++] = c;
        }
    }
    // Up to 9 bytes per UTF-16 unit, two color switches per span.
    if (count > (SIZE_MAX - 128 - 40*n)/16) { free(text); return false; }
    size_t extra = 128 + 40*n + 16*count;
    char *rtf = length <= (SIZE_MAX-extra)/10 ? malloc(extra + length*10) : NULL;
    if (!rtf) { free(text); return false; }
    char *p = rtf;
    p += sprintf(p, "{\\rtf1\\ansi\\uc1{\\colortbl;");
    for (size_t i = 0; i < n; ++i)
        p += sprintf(p, "\\red%d\\green%d\\blue%d;", GetRValue(colors[i]), GetGValue(colors[i]), GetBValue(colors[i]));
    p += sprintf(p, "}\\cf1 ");
    size_t i = 0;
    for (size_t j = 0; j < length; ++j) {
        if (i < count && j == spans[i].range.end) {
            ++i;
            p += sprintf(p, "\\cf1 ");
        }
        if (i < count && j == spans[i].range.start) {
            COLORREF c = xui_win32_color(spans[i].color);
            size_t k = 0;
            while (colors[k] != c) ++k;
            p += sprintf(p, "\\cf%d ", (int)k+1);
        }
        wchar_t c = text[j];
        if (c == '\n') p += sprintf(p, "\\par ");
        else if (c < 32 || c > 126) p += sprintf(p, "\\u%d?", (short)c);
        else {
            if (c == '\\' || c == '{' || c == '}') *p++ = '\\';
            *p++ = (char)c;
        }
    }
    // RichEdit consumes the final paragraph terminator on import.
    strcpy(p, "\\par}");
    CHARFORMAT2W format = {.cbSize = sizeof(format)};
    SendMessageW(edit, EM_GETCHARFORMAT, SCF_DEFAULT, (LPARAM)&format);
    CHARRANGE selection = {0};
    POINT scroll = {0};
    const LRESULT modified = SendMessageW(edit, EM_GETMODIFY, 0, 0);
    SendMessageW(edit, EM_EXGETSEL, 0, (LPARAM)&selection);
    SendMessageW(edit, EM_GETSCROLLPOS, 0, (LPARAM)&scroll);
    SETTEXTEX opts = {reload ? ST_DEFAULT : ST_KEEPUNDO, CP_ACP};
    LRESULT loaded = SendMessageW(edit, EM_SETTEXTEX, (WPARAM)&opts, (LPARAM)rtf);
    free(rtf);
    wchar_t *actual = edit_value(edit);
    bool ok = loaded && actual && !wcscmp(actual, text);
    if (ok) {
        format.dwMask = CFM_FACE | CFM_SIZE;
        SendMessageW(edit, EM_SETCHARFORMAT, SCF_ALL, (LPARAM)&format);
    } else {
        // Restore literal text, even when the file itself starts with an RTF header.
        SetWindowTextW(edit, text);
    }
    if (reload) SendMessageW(edit, EM_EMPTYUNDOBUFFER, 0, 0);
    else {
        SendMessageW(edit, EM_EXSETSEL, 0, (LPARAM)&selection);
        SendMessageW(edit, EM_SETSCROLLPOS, 0, (LPARAM)&scroll);
    }
    SendMessageW(edit, EM_SETMODIFY, reload ? FALSE : modified, 0);
    free(actual);
    free(text);
    return ok;
}

bool _xui_window_host_set_edit_spans(xui_window_host *host, xui_widget_id slot,
    const xui_text_color_span *spans, size_t count, bool reload, const xui_text_span *dirty)
{
    const HWND edit = GetDlgItem(host->hwnd, (int)slot);
    const window_edit *state = edit_state(edit);
    if (!state || !state->rich || state->composing) return false;
    // Independent TOM ranges leave the caret, selection and undo history alone.
    static const IID document_id = {0x8cc497c0,0xa1df,0x11ce,{0x80,0x98,0,0xaa,0,0x47,0xbe,0x5d}};
    IUnknown *object = NULL;
    ITextDocument *doc = NULL;
    if (!SendMessageW(edit, EM_GETOLEINTERFACE, 0, (LPARAM)&object) || !object) return false;
    HRESULT hr = object->lpVtbl->QueryInterface(object, &document_id, (void **)&doc);
    object->lpVtbl->Release(object);
    if (FAILED(hr)) return false;
    LONG level = 0;
    const bool frozen = SUCCEEDED(doc->lpVtbl->Freeze(doc, &level));
    const bool suspended = SUCCEEDED(doc->lpVtbl->Undo(doc, tomSuspend, NULL));
    const bool imported = suspended && !dirty && count && (reload || count > 128) &&
        load_colors(edit, state->text, spans, count, reload);
    bool ok = imported || (suspended && (dirty
        ? (dirty->start == dirty->end || paint_range(doc, (LONG)dirty->start, (LONG)dirty->end, state->text))
        : paint_range(doc, 0, tomForward, state->text)));
    for (size_t i = 0; !imported && ok && i < count; ++i)
        ok = paint_range(doc, (LONG)spans[i].range.start, (LONG)spans[i].range.end,
            xui_win32_color(spans[i].color));
    if (suspended) doc->lpVtbl->Undo(doc, tomResume, NULL);
    if (frozen) doc->lpVtbl->Unfreeze(doc, &level);
    doc->lpVtbl->Release(doc);
    return ok;
}

// RichEdit indexes a paragraph break as one UTF-16 unit, unlike EDIT.
static wchar_t *edit_value(HWND edit)
{
    const window_edit *state = edit_state(edit);
    if (!state || !state->rich) return xui_win32_read_control_text(edit);
    const int length = GetWindowTextLengthW(edit);
    if (length == INT_MAX) return NULL;
    // WM_GETTEXT replaces U+FFFD with a space, shifting UTF-8 span offsets.
    GETTEXTEX request = {((DWORD)length + 1) * sizeof(wchar_t), GT_RAWTEXT, 1200, NULL, NULL};
    wchar_t *text = malloc(request.cb);
    if (!text) return NULL;
    const LRESULT copied = SendMessageW(edit, EM_GETTEXTEX, (WPARAM)&request, (LPARAM)text);
    if (copied < 0 || copied > length) {
        free(text);
        return NULL;
    }
    text[copied] = 0;
    wchar_t *out = text;
    for (const wchar_t *p = text; *p; ++p) {
        if (*p == L'\r' && p[1] == L'\n') continue;
        *out++ = *p == L'\r' ? L'\n' : *p;
    }
    *out = 0;
    return text;
}

char *_xui_window_host_get_edit_text(xui_window_host *window, xui_widget_id slot)
{
    const HWND edit = GetDlgItem(window->hwnd, (int)slot);
    if (!edit_state(edit)) return NULL;
    wchar_t *wide = edit_value(edit);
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

bool _xui_window_host_set_edit_text(xui_window_host *window, xui_widget_id slot, const char *text)
{
    const HWND edit = GetDlgItem(window->hwnd, (int)slot);
    if (!edit_state(edit)) return false;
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

/* Lua counts UTF-8 bytes in the LF-normalized text returned by get_text. */
static bool edit_offset(const wchar_t *text, size_t offset, bool from_bytes, size_t *result)
{
    size_t bytes = 0, native = 0;
    while ((from_bytes ? bytes : native) < offset && text[native]) {
        const unsigned value = text[native++];
        if (value == '\r' && text[native] == '\n') {
            ++native;
            ++bytes;
        } else if (value >= 0xd800 && value <= 0xdbff) {
            const unsigned low = text[native];
            if (low < 0xdc00 || low > 0xdfff) return false;
            ++native;
            bytes += 4;
        } else if (value >= 0xdc00 && value <= 0xdfff) {
            return false;
        } else {
            bytes += value < 0x80 ? 1 : value < 0x800 ? 2 : 3;
        }
    }
    if ((from_bytes ? bytes : native) != offset) return false;
    *result = from_bytes ? native : bytes;
    return true;
}

UINT xui_win32_poll_edit_pointer(HWND edit, size_t *offset)
{
    window_edit *state = edit_state(edit);
    if (!state || !state->rich || !offset) return 0;
    state->track_pointer = true;
    UINT message = state->pointer_message;
    state->pointer_message = 0;
    if (!message || state->composing) return 0;
    if (message == WM_MOUSELEAVE) return message;
    LRESULT native = SendMessageW(edit, EM_CHARFROMPOS, 0, (LPARAM)&state->pointer_point);
    if (native < 0) return 0;
    wchar_t *text = edit_value(edit);
    bool ok = text && edit_offset(text, (size_t)native, false, offset);
    free(text);
    return ok ? message : 0;
}

bool _xui_window_host_get_edit_selection(xui_window_host *window, xui_widget_id slot, size_t *start, size_t *end)
{
    const HWND edit = GetDlgItem(window->hwnd, (int)slot);
    const window_edit *state = edit_state(edit);
    if (!state || state->composing) return false;
    DWORD first = 0, last = 0;
    SendMessageW(edit, EM_GETSEL, (WPARAM)&first, (LPARAM)&last);
    wchar_t *text = edit_value(edit);
    const bool ok = text && edit_offset(text, first, false, start) && edit_offset(text, last, false, end);
    free(text);
    return ok;
}

bool _xui_window_host_set_edit_selection(xui_window_host *window, xui_widget_id slot, size_t start, size_t end)
{
    const HWND edit = GetDlgItem(window->hwnd, (int)slot);
    const window_edit *state = edit_state(edit);
    if (!state || state->composing) return false;
    wchar_t *text = edit_value(edit);
    size_t first, last;
    const bool ok = text && edit_offset(text, start, true, &first) && edit_offset(text, end, true, &last);
    free(text);
    if (!ok) return false;
    SendMessageW(edit, EM_SETSEL, (WPARAM)first, (LPARAM)last);
    SendMessageW(edit, EM_SCROLLCARET, 0, 0);
    return true;
}

bool _xui_window_host_replace_edit_selection(xui_window_host *window, xui_widget_id slot, const char *text)
{
    const HWND edit = GetDlgItem(window->hwnd, (int)slot);
    const window_edit *state = edit_state(edit);
    if (!state || state->mode == XUI_EDIT_READ_ONLY || state->composing || !IsWindowEnabled(edit)) return false;
    wchar_t *wide = native_edit_text(text, state->mode == XUI_EDIT_MULTILINE);
    if (!wide) return false;
    DWORD first = 0, last = 0;
    SendMessageW(edit, EM_GETSEL, (WPARAM)&first, (LPARAM)&last);
    wchar_t *previous = edit_value(edit);
    size_t boundary;
    const size_t limit = (size_t)SendMessageW(edit, EM_GETLIMITTEXT, 0, 0);
    const bool ok = previous && last >= first && edit_offset(previous, first, false, &boundary) &&
        edit_offset(previous, last, false, &boundary) && wcslen(previous) - (last - first) + wcslen(wide) <= limit;
    if (ok) {
        SendMessageW(edit, EM_REPLACESEL, TRUE, (LPARAM)wide);
        SendMessageW(edit, EM_SCROLLCARET, 0, 0);
    }
    free(previous);
    free(wide);
    return ok;
}

void _xui_window_host_remove_control(xui_window_host *window, xui_widget_id slot)
{
    HWND control = GetDlgItem(window->hwnd, (int)slot);
    if (control) DestroyWindow(control);
}

static bool set_select_index(HWND native, int value)
{
    const LRESULT index = SendMessageW(native, CB_SETCURSEL, (WPARAM)(INT_PTR)(value - 1), 0);
    return index == value - 1;
}

static xui_win32_combo_style combo_style(const xui_window_host *window)
{
    const xui_theme theme = xui_get_theme(window->ui);
    const widget *root = &window->ui->widgets[XUI_ROOT];
    const xui_color background = _xui_native_background(window->ui, root->native_background);
    const xui_color text = root->native_text.a ? root->native_text : theme.tree.text;
    const xui_color outline = _xui_control_outline(&theme);
    return (xui_win32_combo_style){background, background, outline, text,
        theme.tree.indicator, theme.tree.selected, outline, 7};
}

void _xui_window_host_update_theme(xui_window_host *window)
{
    const xui_win32_combo_style style = combo_style(window);
    const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    const xui_tree_style tree = window->ui->theme.tree;
    for (HWND control = GetWindow(window->hwnd, GW_CHILD); control; control = GetWindow(control, GW_HWNDNEXT)) {
        window_edit *edit = edit_state(control);
        xui_widget_id id = (xui_widget_id)GetDlgCtrlID(control);
        if (edit && id < window->ui->count) {
            const widget *item = &window->ui->widgets[id];
            xui_color fill = _xui_native_background(window->ui, item->native_background);
            edit->background = xui_win32_color(fill);
            edit->text = xui_win32_color(item->native_text.a ? item->native_text : tree.text);
            xui_win32_edit_scrollbar_set_colors(edit->scrollbar, (xui_win32_scrollbar_colors){fill, tree.indicator, tree.hover});
        } else xui_win32_combo_set_style(control, style);
        InvalidateRect(control, NULL, TRUE);
    }
    leave_dpi_context(previous);
}

static HWND create_select(xui_window_host *window, xui_widget_id slot, const char *const *items,
    size_t count, int selected)
{
    const HWND native = xui_win32_combo_create(window->hwnd, window->instance, (RECT){0, 0, 1, 200},
        (UINT)slot, WS_VSCROLL, true, combo_style(window));
    if (!native) return NULL;
    for (size_t i = 0; i < count; ++i) {
        wchar_t *wide = xui_utf8_to_utf16_alloc(items[i], strlen(items[i]));
        const bool added = wide && SendMessageW(native, CB_ADDSTRING, 0, (LPARAM)wide) >= 0;
        free(wide);
        if (!added) {
            DestroyWindow(native);
            return NULL;
        }
    }
    SendMessageW(native, CB_SETMINVISIBLE, 8, 0);
    if (set_select_index(native, selected)) return native;
    DestroyWindow(native);
    return NULL;
}

static HWND create_checkbox(xui_window_host *window, const xui_layout_control *control)
{
    wchar_t *caption = xui_utf8_to_utf16_alloc(control->text, strlen(control->text));
    if (!caption) return NULL;
    HWND native = CreateWindowExW(0, L"BUTTON", caption, WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 1, 1, window->hwnd, (HMENU)(INT_PTR)control->widget, window->instance, NULL);
    free(caption);
    if (native) SendMessageW(native, BM_SETCHECK, control->value ? BST_CHECKED : BST_UNCHECKED, 0);
    return native;
}

bool _xui_window_host_attach_choice(xui_window_host *window, const xui_layout_control *control)
{
    const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    HWND native = control->type == XUI_LAYOUT_CONTROL_CHECKBOX
        ? create_checkbox(window, control)
        : create_select(window, control->widget, control->items, control->item_count, control->value);
    const bool attached = native && sync_control(window, native, GetDpiForWindow(window->hwnd));
    if (!attached && native) DestroyWindow(native);
    leave_dpi_context(previous);
    return attached;
}

bool _xui_window_host_get_choice(xui_window_host *window, const xui_layout_control *control, int *value)
{
    HWND native = GetDlgItem(window->hwnd, (int)control->widget);
    if (!native) return false;
    if (control->type == XUI_LAYOUT_CONTROL_CHECKBOX)
        *value = SendMessageW(native, BM_GETCHECK, 0, 0) == BST_CHECKED;
    else
        *value = (int)SendMessageW(native, CB_GETCURSEL, 0, 0) + 1;
    return true;
}

bool _xui_window_host_set_choice(xui_window_host *window, const xui_layout_control *control, int value)
{
    HWND native = GetDlgItem(window->hwnd, (int)control->widget);
    if (!native) return false;
    if (control->type == XUI_LAYOUT_CONTROL_CHECKBOX) {
        SendMessageW(native, BM_SETCHECK, value ? BST_CHECKED : BST_UNCHECKED, 0);
        return true;
    }
    return set_select_index(native, value);
}

int _xui_window_host_select_count(xui_window_host *window, xui_widget_id slot)
{
    const HWND native = GetDlgItem(window->hwnd, (int)slot);
    return native ? (int)SendMessageW(native, CB_GETCOUNT, 0, 0) : -1;
}

bool _xui_window_host_set_select_items(xui_window_host *window, xui_widget_id slot,
    const char *const *items, size_t count, int selected)
{
    const HWND old = GetDlgItem(window->hwnd, (int)slot);
    if (!old) return false;
    const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    const bool focused = GetFocus() == old;
    /* Prepare the full replacement before retiring the old, usable control. */
    const HWND native = create_select(window, XUI_ROOT, items, count, selected);
    bool updated = false;
    if (native) {
        SetWindowLongPtrW(native, GWLP_ID, (LONG_PTR)slot);
        DWORD_PTR data = 0;
        updated = (xui_widget_id)GetDlgCtrlID(native) == slot &&
            (!GetWindowSubclass(old, font_proc, 0, &data) || install_font(native, *(control_font *)data)) &&
            SetWindowPos(native, old, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE) &&
            sync_control(window, native, GetDpiForWindow(window->hwnd));
        if (updated) {
            COMBOBOXINFO info = {.cbSize = sizeof(info)};
            if (GetComboBoxInfo(old, &info) && window->choice_popup == info.hwndList)
                window->choice_popup = NULL;
            SendMessageW(old, CB_SHOWDROPDOWN, FALSE, 0);
            if (focused) SetFocus(native);
            DestroyWindow(old);
        } else {
            DestroyWindow(native);
        }
    }
    leave_dpi_context(previous);
    return updated;
}

static wchar_t *optional_wide_string(const char *text)
{
    return text ? xui_utf8_to_utf16_alloc(text, strlen(text)) : NULL;
}

typedef struct {
    const xui_form *form;
    xui_win32_form native;
    xui_color swatches[XUI_FORM_MAX_FIELDS];
    const wchar_t *reset_values[XUI_FORM_MAX_FIELDS];
    xui_color field_color;
    HWND owner;
    bool resetting;
    bool has_swatches;
    bool dispatching;
} window_form;

static void update_form_swatch(window_form *state, size_t index, const char *text)
{
    const size_t length = strlen(text);
    uint32_t rgba;
    xui_color color = state->field_color;
    if ((length == 7 || length == 9) && text[0] == '#' && xui_parse_hex(text + 1, length - 1, &rgba)) {
        if (length == 7) rgba = (rgba << 8) | 255u;
        color = (xui_color){(uint8_t)(rgba >> 24), (uint8_t)(rgba >> 16), (uint8_t)(rgba >> 8), (uint8_t)rgba};
    }
    state->swatches[index] = color;
    HWND swatch = state->native.fields[index].swatch_control;
    if (swatch) InvalidateRect(swatch, NULL, FALSE);
}

static bool submit_window_form(void *context, HWND dialog, bool saving)
{
    window_form *state = context;
    const xui_form *form = state->form;
    const xui_win32_form *native = &state->native;
    if (state->resetting) return true;
    if (state->dispatching) return false;
    const xui_form_submit_fn callback = saving ? form->submit : form->preview;
    if (!callback && (saving || !state->has_swatches)) return true;
    char *values[XUI_FORM_MAX_FIELDS] = {0};
    const char *borrowed[XUI_FORM_MAX_FIELDS];
    const char *message = NULL;
    for (size_t i = 0; i < form->field_count; ++i) {
        wchar_t *wide = xui_win32_form_read_value(&native->fields[i]);
        values[i] = wide ? xui_utf16_to_utf8_alloc(wide, wcslen(wide)) : NULL;
        free(wide);
        if (!values[i]) {
            message = "Could not read form fields";
            break;
        }
        borrowed[i] = values[i];
        if (form->fields[i].color_swatch) update_form_swatch(state, i, values[i]);
    }
    state->dispatching = true;
    if (!message && callback) message = callback(form->context, borrowed, form->field_count);
    const bool accepted = message == NULL;
    if (message) {
        wchar_t *wide = optional_wide_string(message);
        MessageBoxW(dialog, wide ? wide : L"Could not submit form", native->title, MB_OK | MB_ICONWARNING);
        free(wide);
    }
    state->dispatching = false;
    for (size_t i = 0; i < form->field_count; ++i) free(values[i]);
    return accepted;
}

static void update_window_form(void *context, WORD button)
{
    window_form *state = context;
    if (state->dispatching) return;
    const xui_win32_form *native = &state->native;
    if (button == IDRETRY && state->form->reset) {
        state->resetting = true;
        for (size_t i = 0; i < native->field_count; ++i) {
            if (state->reset_values[i]) SetWindowTextW(native->fields[i].control, state->reset_values[i]);
        }
        state->resetting = false;
    }
    const HWND field = native->field_count ? native->fields[0].control : NULL;
    submit_window_form(state, field ? GetParent(field) : state->owner, false);
}

static bool prepare_form_field(xui_win32_form_field *target, const xui_form_field *field)
{
    target->label = optional_wide_string(field->label);
    target->value = optional_wide_string(field->value ? field->value : "");
    target->height = 27;
    target->style = ES_AUTOHSCROLL | (field->password ? ES_PASSWORD : 0);
    if (!target->label || !target->value) return false;
    if (!field->option_count) return true;
    xui_win32_form_option *options = calloc(field->option_count, sizeof(*options));
    if (!options) return false;
    target->options = options;
    target->option_count = field->option_count;
    for (size_t i = 0; i < field->option_count; ++i) {
        options[i].label = optional_wide_string(field->options[i].label);
        options[i].value = optional_wide_string(field->options[i].value);
        if (!options[i].label || !options[i].value) return false;
    }
    return true;
}

xui_form_result _xui_window_host_show_form(xui_window_host *window, const xui_form *form,
    const xui_form_style *style, char *error, size_t capacity)
{
    xui_win32_form_field fields[XUI_FORM_MAX_FIELDS] = {0};
    window_form state = {.form = form, .field_color = style->field, .owner = window->hwnd, .native = {
        .title = optional_wide_string(form->title), .fields = fields, .field_count = form->field_count,
        .accept = optional_wide_string(form->accept), .cancel = optional_wide_string(form->cancel),
        .alternate = optional_wide_string(form->reset ? form->reset : form->alternate),
        .apply = optional_wide_string(form->apply), .preview = submit_window_form, .show_cancel = true,
        .preview_on_enter = form->preview_on_enter,
        .default_cancel = form->default_cancel,
        .alternate_closes = form->alternate != NULL,
    }};
    if (form->apply || form->reset) state.native.accessory = update_window_form;
    state.native.context = &state;
    wchar_t *confirm = optional_wide_string(form->confirm_alternate);
    wchar_t *detail = optional_wide_string(form->detail);
    if (detail) state.native.detail = xui_win32_copy_crlf(detail, wcslen(detail), NULL);
    free(detail);
    bool ready = state.native.title && state.native.accept && state.native.cancel &&
        (!form->detail || state.native.detail) &&
        (!(form->alternate || form->reset) || state.native.alternate) &&
        (!form->confirm_alternate || confirm) && (!form->apply || state.native.apply);
    for (size_t i = 0; i < form->field_count && ready; ++i) {
        const xui_form_field *field = &form->fields[i];
        ready = prepare_form_field(&fields[i], field);
        if (field->color_swatch) {
            state.has_swatches = true;
            update_form_swatch(&state, i, field->value ? field->value : "");
            fields[i].swatch = &state.swatches[i];
        }
        if (field->reset_value) {
            state.reset_values[i] = optional_wide_string(field->reset_value);
            ready = ready && state.reset_values[i];
        }
    }
    const xui_win32_form_style native_style = {
        style->background, style->text, style->heading, style->outline,
        style->button, style->button_pressed, style->focus, {style->background, style->field, style->outline},
    };
    const INT_PTR result = ready ? xui_win32_form_show(window->hwnd, &state.native, &native_style) : -1;
    const bool alternate = result == IDRETRY && (!confirm || MessageBoxW(window->hwnd,
        confirm, state.native.title, MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES);
    for (size_t i = 0; i < form->field_count; ++i) {
        free((void *)fields[i].label);
        free((void *)fields[i].value);
        for (size_t j = 0; j < fields[i].option_count; ++j) {
            free((void *)fields[i].options[j].label);
            free((void *)fields[i].options[j].value);
        }
        free((void *)fields[i].options);
        free((void *)state.reset_values[i]);
    }
    free((void *)state.native.title);
    free((void *)state.native.accept);
    free((void *)state.native.cancel);
    free((void *)state.native.alternate);
    free((void *)state.native.apply);
    free(confirm);
    free((void *)state.native.detail);
    if (result == IDOK) return XUI_FORM_ACCEPTED;
    if (alternate) return XUI_FORM_ALTERNATE;
    if (result == IDCANCEL || result == IDRETRY) return XUI_FORM_CANCELLED;
    snprintf(error, capacity, "Could not open the form");
    return XUI_FORM_ERROR;
}

xui_window_result _xui_window_host_pick_path(xui_window_host *window, xui_dialog_kind kind,
    const xui_dialog_options *options, char **path, char *error, size_t capacity)
{
    *path = NULL;
    wchar_t *title = optional_wide_string(options->title);
    wchar_t *directory = optional_wide_string(options->directory);
    wchar_t *name = optional_wide_string(options->name);
    wchar_t *selected = NULL;
    HRESULT result = E_INVALIDARG;
    if ((!options->title || title) && (!options->directory || directory) && (!options->name || name)) {
        const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
        result = kind == XUI_DIALOG_SAVE
            ? xui_win32_save_path(window->hwnd, title, directory, name, &selected)
            : xui_win32_pick_path(window->hwnd, title, directory, kind == XUI_DIALOG_FOLDER, &selected);
        leave_dpi_context(previous);
    }
    free(title);
    free(directory);
    free(name);
    if (result == S_OK && selected) *path = xui_utf16_to_utf8_alloc(selected, wcslen(selected));
    CoTaskMemFree(selected);
    if (*path) return XUI_WINDOW_OK;
    if (result == S_FALSE) return XUI_WINDOW_NO_RESULT;
    if (result == S_OK) snprintf(error, capacity, "Could not convert the selected path to UTF-8");
    else snprintf(error, capacity, "Could not open the file dialog (0x%08lX)", (unsigned long)result);
    return XUI_WINDOW_ERROR;
}

xui_window_result _xui_window_host_read_clipboard(xui_window_host *window, char **text)
{
    *text = NULL;
    wchar_t *wide = NULL;
    const HRESULT result = xui_win32_read_clipboard(window->hwnd, &wide);
    if (result == S_FALSE) return XUI_WINDOW_NO_RESULT;
    if (result != S_OK) return XUI_WINDOW_ERROR;
    *text = xui_utf16_to_utf8_alloc(wide, wcslen(wide));
    free(wide);
    return *text ? XUI_WINDOW_OK : XUI_WINDOW_ERROR;
}

bool _xui_window_host_write_clipboard(xui_window_host *window, const char *text)
{
    wchar_t *wide = xui_utf8_to_utf16_alloc(text, strlen(text));
    if (!wide) return false;
    const bool copied = xui_win32_write_clipboard(window->hwnd, wide);
    free(wide);
    return copied;
}

xui_window_result _xui_window_host_popup_menu(xui_window_host *window, xui_point point, xui_popup_alignment alignment,
    const xui_rect *widget, const xui_popup_item *items, size_t count, size_t *selected)
{
    const DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    const UINT dpi = GetDpiForWindow(window->hwnd);
    POINT anchor = {lroundf(point.x * dpi / 96.0f), lroundf(point.y * dpi / 96.0f)};
    POINT field_top = {anchor.x, widget ? lroundf(widget->y * dpi / 96.0f) : 0};
    xui_window_result result = XUI_WINDOW_ERROR;
    xui_win32_popup_menu_item *native = dpi && ClientToScreen(window->hwnd, &anchor) &&
        (!widget || ClientToScreen(window->hwnd, &field_top))
        ? calloc(count, sizeof(*native)) : NULL;
    if (native) {
        size_t i = 0;
        for (; i < count; ++i) {
            const char *label = items[i].label;
            wchar_t *wide = label ? xui_utf8_to_utf16_alloc(label, strlen(label)) : NULL;
            if (label && !wide) break;
            native[i] = (xui_win32_popup_menu_item){(UINT)i + 1, wide, items[i].checked, !items[i].enabled};
        }
        if (i == count) {
            const UINT placement = alignment == XUI_POPUP_ALIGN_RIGHT ? TPM_RIGHTALIGN : TPM_LEFTALIGN;
            const xui_theme theme = xui_get_theme(window->ui);
            const xui_win32_combo_style colors = combo_style(window);
            const xui_win32_popup_menu_style style = {{7, colors.background, colors.outline},
                theme.tree.selected, theme.tree.hover, colors.text};
            UINT command;
            if (_xui_win32_popup_menu_show(window->hwnd, window->hwnd, anchor, TPM_RIGHTBUTTON | placement,
                    widget ? &field_top : NULL, native, count, style, &command)) {
                *selected = command;
                result = command ? XUI_WINDOW_OK : XUI_WINDOW_NO_RESULT;
            }
        }
        while (i) free((void *)native[--i].label);
        free(native);
    }
    leave_dpi_context(previous);
    return result;
}
