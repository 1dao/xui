#define COBJMACROS
#include "win32.h"
#include "ui.inl"
#include "utils.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <oleacc.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static int smaller(int a, int b) { return a < b ? a : b; }
static int larger(int a, int b) { return a > b ? a : b; }

static bool frame_contains(xui_rect bounds, xui_point point)
{
    return point.x >= bounds.x && point.x < bounds.x + bounds.width &&
        point.y >= bounds.y && point.y < bounds.y + bounds.height;
}

LRESULT xui_win32_frame_hit_test(HWND window, LPARAM position, int resize_border,
    xui_rect caption, const xui_rect *caption_exclusions, size_t exclusion_count)
{
    POINT point = {GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    RECT client;
    const UINT dpi = GetDpiForWindow(window);
    if (!dpi || !ScreenToClient(window, &point) || !GetClientRect(window, &client)) return HTCLIENT;

    if (resize_border > 0 && !IsZoomed(window)) {
        const int edge = MulDiv(resize_border, dpi, 96);
        const bool left = point.x < edge, right = point.x >= client.right - edge;
        if (point.y < edge) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
        if (point.y >= client.bottom - edge) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
        if (left || right) return left ? HTLEFT : HTRIGHT;
    }

    const float scale = dpi / 96.0f;
    const xui_point logical = {point.x / scale, point.y / scale};
    if (!frame_contains(caption, logical)) return HTCLIENT;
    for (size_t i = 0; caption_exclusions && i < exclusion_count; ++i) {
        if (frame_contains(caption_exclusions[i], logical)) return HTCLIENT;
    }
    return HTCAPTION;
}

void xui_win32_confirm(HWND owner, const wchar_t *title, xui_click_fn on_confirm, void *context)
{
    if (on_confirm && MessageBoxW(owner, title, L"确认", MB_OKCANCEL | MB_DEFBUTTON2) == IDOK) {
        on_confirm(context);
    }
}

bool xui_win32_place_control(HWND control, xui_rect bounds, UINT dpi, bool sync_visibility)
{
    if (!control || !dpi || bounds.width < 0 || bounds.height < 0) return false;
    const double scale = dpi / 96.0;
    const double pixels[] = {
        round(bounds.x * scale), round(bounds.y * scale),
        round(bounds.width * scale), round(bounds.height * scale)
    };
    for (size_t i = 0; i < ARRAYSIZE(pixels); ++i) {
        if (!(pixels[i] >= INT_MIN && pixels[i] <= INT_MAX)) return false;
    }
    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
    if (sync_visibility) {
        flags |= pixels[2] > 0 && pixels[3] > 0 ? SWP_SHOWWINDOW :
            SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE;
    }
    return SetWindowPos(control, NULL, (int)pixels[0], (int)pixels[1],
        (int)pixels[2], (int)pixels[3], flags) != FALSE;
}

bool xui_win32_sync_slot(HWND control, const xui_ui *ui, xui_widget_id slot, UINT dpi)
{
    xui_rect bounds = {0};
    xui_get_visible_bounds(ui, slot, &bounds);
    return xui_win32_place_control(control, bounds, dpi, true);
}

COLORREF xui_win32_color(xui_color color)
{
    return RGB(color.r, color.g, color.b);
}

void xui_win32_paint_rect(HDC dc, RECT bounds, xui_color fill, xui_color outline)
{
    const HBRUSH brush = (HBRUSH)GetStockObject(DC_BRUSH);
    SetDCBrushColor(dc, xui_win32_color(fill));
    FillRect(dc, &bounds, brush);
    SetDCBrushColor(dc, xui_win32_color(outline));
    FrameRect(dc, &bounds, brush);
}

void xui_win32_paint_rounded_rect(HDC dc, RECT bounds, int diameter, xui_color fill, xui_color outline)
{
    if (diameter <= 0) {
        xui_win32_paint_rect(dc, bounds, fill, outline);
        return;
    }
    const HGDIOBJ brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const HGDIOBJ pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, xui_win32_color(fill));
    SetDCPenColor(dc, xui_win32_color(outline));
    RoundRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom, diameter, diameter);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}

typedef struct {
    bool framed, composing;
    xui_win32_edit_frame frame;
    const wchar_t *placeholder;
    xui_color placeholder_color;
    int placeholder_line_height;
    wchar_t name[];
} named_edit;

static void paint_edit_frame(HWND edit, HDC dc, const xui_win32_edit_frame *frame)
{
    RECT bounds = {0};
    if (!GetWindowRect(edit, &bounds)) return;
    OffsetRect(&bounds, -bounds.left, -bounds.top);
    const UINT dpi = GetDpiForWindow(edit);
    const int horizontal = MulDiv(6, dpi, 96), vertical = MulDiv(4, dpi, 96);
    const int saved = SaveDC(dc);
    if (!saved) return;
    // Leave the EDIT client and any native scrollbars to the system.
    ExcludeClipRect(dc, horizontal, vertical, bounds.right - horizontal, bounds.bottom - vertical);
    xui_win32_paint_rect(dc, bounds, frame->surround, frame->surround);
    xui_win32_paint_rounded_rect(dc, bounds, MulDiv(12, dpi, 96), frame->fill, frame->outline);
    RestoreDC(dc, saved);
}

static LRESULT CALLBACK named_edit_proc(HWND edit, UINT message, WPARAM wparam, LPARAM lparam,
                                        UINT_PTR id, DWORD_PTR context)
{
    named_edit *state = (named_edit *)context;
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(edit, named_edit_proc, id);
        free(state);
        return DefSubclassProc(edit, message, wparam, lparam);
    }
    if (message == WM_IME_STARTCOMPOSITION) {
        state->composing = true;
    } else if (message == WM_IME_ENDCOMPOSITION || message == WM_KILLFOCUS) {
        state->composing = false;
    }
    if (state->placeholder && (message == WM_SETFOCUS || message == WM_KILLFOCUS ||
        message == WM_IME_STARTCOMPOSITION || message == WM_IME_ENDCOMPOSITION)) {
        InvalidateRect(edit, NULL, TRUE);
    }
    if (state->framed && message == WM_NCCALCSIZE) {
        RECT *bounds = wparam ? ((NCCALCSIZE_PARAMS *)lparam)->rgrc : (RECT *)lparam;
        const UINT dpi = GetDpiForWindow(edit);
        const int horizontal = smaller(MulDiv(6, dpi, 96), (bounds->right - bounds->left) / 2);
        const int vertical = smaller(MulDiv(4, dpi, 96), (bounds->bottom - bounds->top) / 2);
        InflateRect(bounds, -horizontal, -vertical);
    }
    const bool framed = state->framed;
    const bool paint_placeholder = state->placeholder && (message == WM_PAINT || message == WM_PRINTCLIENT);
    const LRESULT result = DefSubclassProc(edit, message, wparam, lparam);
    if (paint_placeholder && !state->composing && GetFocus() != edit && GetWindowTextLengthW(edit) == 0) {
        HDC dc = message == WM_PAINT ? GetDC(edit) : (HDC)wparam;
        if (dc) {
            RECT bounds = {0};
            GetClientRect(edit, &bounds);
            const LRESULT margins = SendMessageW(edit, EM_GETMARGINS, 0, 0);
            bounds.left += LOWORD(margins);
            bounds.right -= HIWORD(margins);
            bounds.bottom = smaller(bounds.bottom, MulDiv(state->placeholder_line_height, GetDpiForWindow(edit), 96));
            xui_win32_paint_control_text(dc, edit, bounds, state->placeholder, -1, state->placeholder_color, DT_LEFT);
            if (message == WM_PAINT) ReleaseDC(edit, dc);
        }
    }
    if (!framed) return result;
    if (message == WM_NCHITTEST && result != HTHSCROLL && result != HTVSCROLL) return HTCLIENT;
    if (message == WM_NCPAINT) {
        HDC dc = GetWindowDC(edit);
        if (dc) {
            paint_edit_frame(edit, dc, &state->frame);
            ReleaseDC(edit, dc);
        }
    } else if (message == WM_PRINT && (lparam & PRF_NONCLIENT)) {
        paint_edit_frame(edit, (HDC)wparam, &state->frame);
    }
    return result;
}

static named_edit *edit_state(HWND edit)
{
    DWORD_PTR state = 0;
    return edit && GetWindowSubclass(edit, named_edit_proc, 0, &state) ? (named_edit*)state : NULL;
}

HWND xui_win32_edit_find(HWND parent, const wchar_t *name)
{
    if (!parent || !name || !*name) return NULL;
    for (HWND child = GetWindow(parent, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        const named_edit *state = edit_state(child);
        if (state && wcscmp(state->name, name) == 0) return child;
    }
    return NULL;
}

HWND xui_win32_edit_create(HWND parent, HINSTANCE instance, RECT bounds, const xui_win32_edit_spec *spec)
{
    if (!parent || !spec || !spec->name || !*spec->name || xui_win32_edit_find(parent, spec->name)) return NULL;
    const size_t length = wcslen(spec->name);
    if (length >= (SIZE_MAX - sizeof(named_edit)) / sizeof(wchar_t)) return NULL;
    named_edit *state = calloc(1, sizeof(*state) + (length + 1) * sizeof(*state->name));
    if (!state) return NULL;
    memcpy(state->name, spec->name, (length + 1) * sizeof(*state->name));
    state->framed = spec->frame != NULL;
    if (spec->frame) state->frame = *spec->frame;

    const HWND edit = CreateWindowExW(0, L"EDIT", spec->text, WS_CHILD | WS_TABSTOP | spec->style,
        bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, parent,
        (HMENU)(UINT_PTR)spec->id, instance, NULL);
    if (!edit || !SetWindowSubclass(edit, named_edit_proc, 0, (DWORD_PTR)state)) {
        if (edit) DestroyWindow(edit);
        free(state);
        return NULL;
    }
    if (spec->frame) SetWindowPos(edit, NULL, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    if (spec->text_limit) SendMessageW(edit, EM_SETLIMITTEXT, spec->text_limit, 0);
    if (spec->placeholder) SendMessageW(edit, EM_SETCUEBANNER, TRUE, (LPARAM)spec->placeholder);
    return edit;
}

void xui_win32_edit_set_frame(HWND edit, xui_win32_edit_frame frame)
{
    named_edit *state = edit_state(edit);
    if (state && state->framed) {
        state->frame = frame;
        RedrawWindow(edit, NULL, NULL, RDW_INVALIDATE | RDW_FRAME | RDW_ERASE);
    }
}

void xui_win32_edit_set_multiline_placeholder(HWND edit, const wchar_t *text, xui_color color, int line_height)
{
    named_edit *state = edit_state(edit);
    if (!state || !(GetWindowLongW(edit, GWL_STYLE) & ES_MULTILINE)) return;
    state->placeholder = text && *text && line_height > 0 ? text : NULL;
    state->placeholder_color = color;
    state->placeholder_line_height = line_height;
    InvalidateRect(edit, NULL, TRUE);
}

bool xui_win32_edit_is_composing(HWND edit)
{
    const named_edit *state = edit_state(edit);
    return state && state->composing;
}

void xui_win32_paint_icon_button(const DRAWITEMSTRUCT *item, xui_win32_icon_button_style style)
{
    xui_win32_paint_rect(item->hDC, item->rcItem, style.background, style.background);
    if (item->itemState & (ODS_DISABLED | ODS_GRAYED)) return;
    if (item->itemState & (ODS_SELECTED | ODS_FOCUS)) {
        const xui_color surface = item->itemState & ODS_SELECTED ? style.pressed : style.background;
        xui_win32_paint_rounded_rect(item->hDC, item->rcItem,
            MulDiv(12, GetDpiForWindow(item->hwndItem), 96), surface, style.outline);
    }
}

void xui_win32_paint_control_text(HDC dc, HWND control, RECT bounds, const wchar_t *text, int length,
                                  xui_color color, UINT alignment)
{
    const HFONT font = GetWindowFont(control);
    const HGDIOBJ previous = font ? SelectObject(dc, font) : NULL;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, xui_win32_color(color));
    DrawTextW(dc, text, length, &bounds, alignment | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (previous) SelectObject(dc, previous);
}

void xui_win32_paint_three_marks(HDC dc, POINT center, int width, int height, int step, xui_color color)
{
    const LONG left = center.x - width / 2;
    const HBRUSH brush = (HBRUSH)GetStockObject(DC_BRUSH);
    SetDCBrushColor(dc, xui_win32_color(color));
    for (int i = -1; i <= 1; ++i) {
        const LONG top = center.y + i * step - height / 2;
        const RECT mark = {left, top, left + width, top + height};
        FillRect(dc, &mark, brush);
    }
}

void xui_win32_paint_chevron(HDC dc, POINT center, int half_width, bool up, xui_color color)
{
    const int dy = (up ? -1 : 1) * (half_width / 2);
    const HGDIOBJ pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCPenColor(dc, xui_win32_color(color));
    MoveToEx(dc, center.x - half_width, center.y - dy, NULL);
    LineTo(dc, center.x, center.y + dy);
    LineTo(dc, center.x + half_width + 1, center.y - dy + (up ? 1 : -1));
    SelectObject(dc, pen);
}

static LRESULT CALLBACK close_button_proc(HWND button, UINT message, WPARAM wparam, LPARAM lparam,
                                          UINT_PTR id, DWORD_PTR hovered)
{
    if (message == WM_MOUSEMOVE) {
        RECT bounds = {0};
        GetClientRect(button, &bounds);
        // A pressed button captures the mouse and still receives moves outside its bounds.
        const bool inside = PtInRect(&bounds, (POINT){GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)}) != FALSE;
        if (inside != (hovered != 0)) {
            SetWindowSubclass(button, close_button_proc, id, inside);
            if (inside) {
                TRACKMOUSEEVENT tracking = {sizeof(tracking), TME_LEAVE, button, 0};
                TrackMouseEvent(&tracking);
            }
            InvalidateRect(button, NULL, FALSE);
        }
    } else if (message == WM_MOUSELEAVE && hovered) {
        SetWindowSubclass(button, close_button_proc, id, 0);
        InvalidateRect(button, NULL, FALSE);
    } else if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(button, close_button_proc, id);
    }
    return DefSubclassProc(button, message, wparam, lparam);
}

bool xui_win32_attach_close_button(HWND button)
{
    return SetWindowSubclass(button, close_button_proc, 0, 0) != FALSE;
}

void xui_win32_paint_close_button(const DRAWITEMSTRUCT *item, xui_win32_close_button_style style)
{
    const HWND button = item->hwndItem;
    const bool enabled = IsWindowEnabled(button) && !(item->itemState & ODS_DISABLED);
    DWORD_PTR hovered = 0;
    GetWindowSubclass(button, close_button_proc, 0, &hovered);
    const bool hot = enabled && hovered;
    const xui_color close_red = {196, 43, 28, 255};
    const xui_color white = {255, 255, 255, 255};
    const xui_color fill = hot ? close_red : (item->itemState & ODS_SELECTED) ? style.pressed : style.background;
    const xui_color ink = hot ? white : enabled ? style.text : style.disabled_text;
    xui_win32_paint_rect(item->hDC, item->rcItem, fill, fill);
    xui_win32_paint_control_text(item->hDC, button, item->rcItem, L"\u00d7", 1, ink, DT_CENTER);
    if (item->itemState & ODS_FOCUS) DrawFocusRect(item->hDC, &item->rcItem);
}

static void _xui_win32_fit_dropdown(HWND popup, HWND anchor, HWND host, WINDOWPOS *position)
{
    if (!position || !(position->flags & SWP_SHOWWINDOW)) return;
    RECT field = {0}, client = {0}, bounds = {0};
    if (!GetWindowRect(anchor, &field) || !GetClientRect(host, &client) || !GetWindowRect(popup, &bounds)) return;
    MapWindowPoints(host, NULL, (POINT*)&client, 2);
    MONITORINFO monitor = {.cbSize = sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromWindow(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) {
        client.top = larger(client.top, monitor.rcWork.top);
        client.bottom = smaller(client.bottom, monitor.rcWork.bottom);
    }
    const LONG height = position->flags & SWP_NOSIZE ? bounds.bottom - bounds.top : position->cy;
    const LONG below = larger(0, client.bottom - field.bottom);
    const LONG above = larger(0, field.top - client.top);
    if (height <= below || (!above && !below)) return;
    const bool open_above = above > below;
    position->cy = smaller(height, open_above ? above : below);
    position->y = open_above ? field.top - position->cy : field.bottom;
    if (position->flags & SWP_NOSIZE) position->cx = bounds.right - bounds.left;
    if (position->flags & SWP_NOMOVE) position->x = bounds.left;
    position->flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
}

static HRGN popup_region(int width, int height, int inset, UINT dpi, int radius)
{
    const int diameter = larger(0, MulDiv(2 * radius, dpi, 96) - 2 * inset);
    // GDI rounded regions leave out the last right and bottom pixels at the nominal bounds.
    if (!diameter) return CreateRectRgn(inset, inset, width - inset, height - inset);
    return CreateRoundRectRgn(inset, inset, width - inset + 1, height - inset + 1, diameter, diameter);
}

static bool _xui_win32_round_popup(HWND popup, UINT dpi, int radius)
{
    RECT bounds = {0};
    if (!GetWindowRect(popup, &bounds)) return false;
    const HRGN region = popup_region(bounds.right - bounds.left, bounds.bottom - bounds.top, 0, dpi, radius);
    if (!region) return false;
    if (SetWindowRgn(popup, region, TRUE)) return true;
    DeleteObject(region);
    return false;
}

static void _xui_win32_clip_popup_client(HWND popup, HDC dc, UINT dpi, int radius)
{
    RECT bounds = {0};
    POINT client = {0};
    if (!IsWindowVisible(popup) || !GetWindowRect(popup, &bounds) || !ClientToScreen(popup, &client)) return;
    const HRGN inside = popup_region(bounds.right - bounds.left, bounds.bottom - bounds.top,
        MulDiv(1, dpi, 96), dpi, radius);
    if (!inside) return;
    OffsetRgn(inside, bounds.left - client.x, bounds.top - client.y);
    ExtSelectClipRgn(dc, inside, RGN_AND);
    DeleteObject(inside);
}

static void paint_popup_outline(HWND popup, HDC dc, UINT dpi, xui_win32_popup_style style)
{
    RECT bounds = {0};
    if (!GetWindowRect(popup, &bounds)) return;
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    const int border = MulDiv(1, dpi, 96);
    if (width <= 2 * border || height <= 2 * border) return;

    const HRGN outer = popup_region(width, height, 0, dpi, style.radius);
    const HRGN inner = popup_region(width, height, border, dpi, style.radius);
    const HBRUSH background = CreateSolidBrush(xui_win32_color(style.background));
    const HBRUSH brush = CreateSolidBrush(xui_win32_color(style.outline));
    const int rim = MulDiv(3, dpi, 96);
    // WM_PRINT can target an unclipped rectangular bitmap. Clear the native
    // frame outside the rounded outline too, even if window clipping failed.
    if (outer && background) {
        const HRGN corners = CreateRectRgn(0, 0, width, height);
        if (corners) {
            if (CombineRgn(corners, corners, outer, RGN_DIFF) != ERROR)
                FillRgn(dc, corners, background);
            DeleteObject(corners);
        }
        FrameRgn(dc, outer, background, rim, rim);
    }
    if (outer && inner && brush && CombineRgn(outer, outer, inner, RGN_DIFF) != ERROR) {
        FillRgn(dc, outer, brush);
    }
    if (outer) DeleteObject(outer);
    if (inner) DeleteObject(inner);
    if (background) DeleteObject(background);
    if (brush) DeleteObject(brush);
}

static void _xui_win32_repaint_popup_outline(HWND popup, UINT message, WPARAM wparam, LPARAM lparam, UINT dpi,
                                     xui_win32_popup_style style)
{
    if (message == WM_NCPAINT || message == WM_PAINT) {
        HDC dc = GetWindowDC(popup);
        if (dc) {
            paint_popup_outline(popup, dc, dpi, style);
            ReleaseDC(popup, dc);
        }
    } else if (message == WM_PRINT && (lparam & PRF_NONCLIENT)) {
        paint_popup_outline(popup, (HDC)wparam, dpi, style);
    }
}

typedef struct {
    HWND combo, list, scrollbar;
    RECT scrollbar_bounds, scrollbar_popup;
    int thumb_top, thumb_bottom;
    xui_win32_combo_style style;
    bool fit_to_parent, rounding;
} styled_combo;

static bool combo_item_text(HWND combo, WPARAM index, wchar_t **out)
{
    *out = NULL;
    const LRESULT length = SendMessageW(combo, CB_GETLBTEXTLEN, index, 0);
    if (length == CB_ERR) return true;
    if (length < 0 || (size_t)length >= SIZE_MAX / sizeof(wchar_t)) return false;
    wchar_t *label = malloc(((size_t)length + 1) * sizeof(*label));
    if (!label) return false;
    if (SendMessageW(combo, CB_GETLBTEXT, index, (LPARAM)label) == CB_ERR) free(label);
    else *out = label;
    return true;
}

static void paint_combo_field(HWND combo, HDC dc, const wchar_t *label, xui_win32_combo_style style)
{
    const bool enabled = IsWindowEnabled(combo);
    const xui_color text = enabled ? style.text : style.disabled_text;
    const xui_color fill = enabled ? style.background : style.disabled_background;
    const UINT dpi = GetDpiForWindow(combo);
    RECT bounds = {0};
    if (!GetClientRect(combo, &bounds)) return;
    xui_win32_paint_rect(dc, bounds, style.background, style.background);
    xui_win32_paint_rounded_rect(dc, bounds, MulDiv(2 * style.radius, dpi, 96), fill, style.outline);
    const int center_x = bounds.right - MulDiv(12, dpi, 96);
    const int center_y = bounds.bottom / 2;
    const int half = MulDiv(4, dpi, 96);
    xui_win32_paint_chevron(dc, (POINT){center_x, center_y}, half, false, text);
    bounds.left += MulDiv(8, dpi, 96);
    bounds.right = center_x - 2 * half;
    xui_win32_paint_control_text(dc, combo, bounds, label ? label : L"", -1, text, DT_LEFT);
}

static bool combo_scrollbar_info(HWND list, SCROLLBARINFO *bar)
{
    bar->cbSize = sizeof(*bar);
    return GetScrollBarInfo(list, OBJID_VSCROLL, bar) &&
        !(bar->rgstate[0] & (STATE_SYSTEM_INVISIBLE | STATE_SYSTEM_OFFSCREEN)) &&
        !IsRectEmpty(&bar->rcScrollBar);
}

static void paint_combo_scrollbar(HDC dc, RECT track, const SCROLLBARINFO *scrollbar,
    UINT dpi, xui_win32_combo_style style)
{
    xui_win32_paint_rect(dc, track, style.background, style.background);
    const int width = MulDiv(3, dpi, 96);
    const int left = (track.left + track.right - width) / 2;
    RECT thumb = {left, track.top + scrollbar->xyThumbTop, left + width,
        track.top + scrollbar->xyThumbBottom};
    if (IntersectRect(&thumb, &thumb, &track))
        xui_win32_paint_rect(dc, thumb, style.disabled_text, style.disabled_text);
}

static void update_combo_scrollbar(styled_combo *state, UINT dpi)
{
    const HWND list = state->list;
    SCROLLBARINFO bar = {0};
    RECT popup;
    if (!IsWindowVisible(list) || !combo_scrollbar_info(list, &bar) || !GetWindowRect(list, &popup)) {
        if (state->scrollbar) ShowWindow(state->scrollbar, SW_HIDE);
        return;
    }

    // The native list paints during scrollbar tracking as well as window paints.
    // Let the compositor keep the themed strip above it while input still reaches the list.
    if (!state->scrollbar) {
        const DWORD ex = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
        state->scrollbar = CreateWindowExW(ex, L"STATIC", NULL, WS_POPUP, 0, 0, 0, 0,
            list, NULL, GetModuleHandleW(NULL), NULL);
        if (!state->scrollbar) return;
    }
    const RECT bounds = bar.rcScrollBar;
    const bool moved = !EqualRect(&state->scrollbar_bounds, &bounds) || !EqualRect(&state->scrollbar_popup, &popup);
    if (!moved && state->thumb_top == bar.xyThumbTop && state->thumb_bottom == bar.xyThumbBottom &&
        IsWindowVisible(state->scrollbar)) return;
    SIZE size = {bounds.right - bounds.left, bounds.bottom - bounds.top};
    POINT destination = {bounds.left, bounds.top}, source = {0, 0};
    const HDC screen = GetDC(NULL);
    if (!screen) return;
    const HDC dc = CreateCompatibleDC(screen);
    const HBITMAP bitmap = dc ? CreateCompatibleBitmap(screen, size.cx, size.cy) : NULL;
    if (bitmap) {
        const HGDIOBJ previous = SelectObject(dc, bitmap);
        paint_combo_scrollbar(dc, (RECT){0, 0, size.cx, size.cy}, &bar, dpi, state->style);
        if (UpdateLayeredWindow(state->scrollbar, screen, &destination, &size, dc, &source, 0, NULL, ULW_OPAQUE)) {
            if (moved) {
                const int inset = MulDiv(1, dpi, 96);
                const HRGN region = popup_region(popup.right - popup.left, popup.bottom - popup.top,
                    inset, dpi, state->style.radius);
                if (region) {
                    OffsetRgn(region, popup.left - bounds.left, popup.top - bounds.top);
                    if (!SetWindowRgn(state->scrollbar, region, FALSE)) DeleteObject(region);
                }
            }
            state->scrollbar_bounds = bounds;
            state->scrollbar_popup = popup;
            state->thumb_top = bar.xyThumbTop;
            state->thumb_bottom = bar.xyThumbBottom;
            if (!IsWindowVisible(state->scrollbar))
                SetWindowPos(state->scrollbar, HWND_TOPMOST, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
        }
        SelectObject(dc, previous);
        DeleteObject(bitmap);
    }
    if (dc) DeleteDC(dc);
    ReleaseDC(NULL, screen);
}

static LRESULT CALLBACK combo_list_proc(HWND list, UINT message, WPARAM wparam, LPARAM lparam,
                                         UINT_PTR id, DWORD_PTR context)
{
    styled_combo *state = (styled_combo *)context;
    if (message == WM_NCDESTROY) {
        if (state->scrollbar) DestroyWindow(state->scrollbar);
        state->scrollbar = NULL;
        state->list = NULL;
        RemoveWindowSubclass(list, combo_list_proc, id);
        return DefSubclassProc(list, message, wparam, lparam);
    }
    const xui_win32_combo_style style = state->style;
    const HWND combo = state->combo;
    const UINT dpi = GetDpiForWindow(combo);
    if (message == WM_ERASEBKGND) {
        RECT bounds = {0};
        GetClientRect(list, &bounds);
        xui_win32_paint_rect((HDC)wparam, bounds, style.background, style.background);
        return 1;
    }
    if (message == WM_WINDOWPOSCHANGING && state->fit_to_parent)
        _xui_win32_fit_dropdown(list, combo, GetParent(combo), (WINDOWPOS*)lparam);
    const LRESULT result = DefSubclassProc(list, message, wparam, lparam);
    DWORD_PTR current = 0;
    if (!GetWindowSubclass(list, combo_list_proc, id, &current) || current != context) return result;
    if (message == WM_WINDOWPOSCHANGED && IsWindow(list)) {
        const WINDOWPOS *position = (const WINDOWPOS *)lparam;
        if (position->flags & SWP_HIDEWINDOW) SetWindowRgn(list, NULL, FALSE);
    }
    // SetWindowRgn itself sends position messages and can trigger a repaint.
    if (!state->rounding && style.radius > 0 && IsWindowVisible(list) &&
        (message == WM_WINDOWPOSCHANGED || message == WM_PAINT || message == WM_NCPAINT)) {
        RECT clip, bounds;
        if (GetWindowRect(list, &bounds) && (GetWindowRgnBox(list, &clip) != COMPLEXREGION ||
            clip.left || clip.top || clip.right != bounds.right - bounds.left ||
            clip.bottom != bounds.bottom - bounds.top)) {
            state->rounding = true;
            _xui_win32_round_popup(list, dpi, style.radius);
            if (!GetWindowSubclass(list, combo_list_proc, id, &current) || current != context) return result;
            state->rounding = false;
        }
    }
    if (message == WM_PRINT && (lparam & PRF_NONCLIENT)) {
        SCROLLBARINFO bar = {0};
        RECT bounds;
        if (combo_scrollbar_info(list, &bar) && GetWindowRect(list, &bounds)) {
            OffsetRect(&bar.rcScrollBar, -bounds.left, -bounds.top);
            paint_combo_scrollbar((HDC)wparam, bar.rcScrollBar, &bar, dpi, style);
        }
    }
    _xui_win32_repaint_popup_outline(list, message, wparam, lparam, dpi,
        (xui_win32_popup_style){style.radius, style.background, style.outline});
    switch (message) {
    case WM_WINDOWPOSCHANGED: case WM_PAINT: case WM_NCPAINT: case WM_VSCROLL:
    case WM_MOUSEWHEEL: case WM_KEYDOWN: case LB_SETTOPINDEX: case WM_NCLBUTTONDOWN:
        update_combo_scrollbar(state, dpi);
        break;
    }
    return result;
}

static LRESULT CALLBACK combo_field_proc(HWND combo, UINT message, WPARAM wparam, LPARAM lparam,
                                          UINT_PTR id, DWORD_PTR context)
{
    styled_combo *state = (styled_combo *)context;
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(combo, combo_field_proc, id);
        if (state->list) RemoveWindowSubclass(state->list, combo_list_proc, id);
        if (state->scrollbar) DestroyWindow(state->scrollbar);
        free(state);
        return DefSubclassProc(combo, message, wparam, lparam);
    }
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT || message == WM_PRINTCLIENT) {
        wchar_t *label;
        if (!combo_item_text(combo, SendMessageW(combo, CB_GETCURSEL, 0, 0), &label))
            return DefSubclassProc(combo, message, wparam, lparam);
        const xui_win32_combo_style style = state->style;
        if (message == WM_PAINT) {
            PAINTSTRUCT paint = {0};
            paint_combo_field(combo, BeginPaint(combo, &paint), label, style);
            EndPaint(combo, &paint);
        } else {
            paint_combo_field(combo, (HDC)wparam, label, style);
        }
        free(label);
        return 0;
    }
    const LRESULT result = DefSubclassProc(combo, message, wparam, lparam);
    if (message == CB_SETCURSEL || message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_ENABLE)
        InvalidateRect(combo, NULL, FALSE);
    return result;
}

bool xui_win32_combo_set_style(HWND combo, xui_win32_combo_style style)
{
    if (GetWindowThreadProcessId(combo, NULL) != GetCurrentThreadId() ||
        style.radius < 0 || style.radius > INT_MAX / 2) return false;
    DWORD_PTR context = 0;
    if (!GetWindowSubclass(combo, combo_field_proc, 0, &context)) return false;
    styled_combo *state = (styled_combo *)context;
    state->style = style;
    SetRectEmpty(&state->scrollbar_bounds);
    InvalidateRect(combo, NULL, FALSE);
    const HWND list = state->list;
    if (IsWindowVisible(list)) {
        _xui_win32_round_popup(list, GetDpiForWindow(combo), style.radius);
        RedrawWindow(list, NULL, NULL, RDW_INVALIDATE | RDW_FRAME);
    }
    return true;
}

static bool attach_combo(HWND combo, xui_win32_combo_style style, bool fit_to_parent)
{
    COMBOBOXINFO info = {0};
    info.cbSize = sizeof(info);
    if (!GetComboBoxInfo(combo, &info) || !info.hwndList) return false;
    styled_combo *state = malloc(sizeof(*state));
    if (!state) return false;
    *state = (styled_combo){.combo = combo, .list = info.hwndList, .style = style, .fit_to_parent = fit_to_parent};
    const DWORD_PTR context = (DWORD_PTR)state;
    if (!SetWindowSubclass(combo, combo_field_proc, 0, context)) {
        free(state);
        return false;
    }
    if (!SetWindowSubclass(info.hwndList, combo_list_proc, 0, context)) {
        RemoveWindowSubclass(combo, combo_field_proc, 0);
        free(state);
        return false;
    }
    InvalidateRect(combo, NULL, FALSE);
    return true;
}

static bool paint_combo_item(const DRAWITEMSTRUCT *item)
{
    DWORD_PTR context = 0;
    if (!item || item->CtlType != ODT_COMBOBOX || !item->hDC ||
        !GetWindowSubclass(item->hwndItem, combo_field_proc, 0, &context)) return false;
    const styled_combo state = *(const styled_combo *)context;
    wchar_t *label = NULL;
    if (item->itemID != (UINT)-1 && !combo_item_text(state.combo, item->itemID, &label)) return false;
    const xui_win32_combo_style style = state.style;
    const bool enabled = IsWindowEnabled(state.combo) && !(item->itemState & ODS_DISABLED);
    const bool field = (item->itemState & ODS_COMBOBOXEDIT) != 0;
    const bool selected = !field && (item->itemState & ODS_SELECTED);
    const xui_color fill = selected ? style.selection : style.background;
    const bool focused = !field && (item->itemState & ODS_FOCUS);
    const xui_color outline = focused ? style.focus : fill;
    const UINT dpi = GetDpiForWindow(state.combo);
    const int saved = SaveDC(item->hDC);
    if (saved && !field) _xui_win32_clip_popup_client(state.list, item->hDC, dpi, style.radius);
    if (selected || focused) {
        xui_win32_paint_rect(item->hDC, item->rcItem, style.background, style.background);
        RECT highlight = item->rcItem;
        InflateRect(&highlight, -MulDiv(3, dpi, 96), -MulDiv(2, dpi, 96));
        xui_win32_paint_rounded_rect(item->hDC, highlight, MulDiv(2 * style.radius, dpi, 96), fill, outline);
    } else {
        xui_win32_paint_rect(item->hDC, item->rcItem, fill, outline);
    }
    RECT text = item->rcItem;
    text.left += MulDiv(field ? 6 : 8, dpi, 96);
    xui_win32_paint_control_text(item->hDC, state.combo, text, label ? label : L"", -1,
        enabled ? style.text : style.disabled_text, DT_LEFT);
    if (saved) RestoreDC(item->hDC, saved);
    free(label);
    return true;
}

static LRESULT CALLBACK combo_parent_proc(HWND parent, UINT message, WPARAM wparam, LPARAM lparam,
    UINT_PTR id, DWORD_PTR context)
{
    (void)context;
    if (message == WM_DRAWITEM && paint_combo_item((const DRAWITEMSTRUCT *)lparam)) return TRUE;
    if (message == WM_NCDESTROY) RemoveWindowSubclass(parent, combo_parent_proc, id);
    return DefSubclassProc(parent, message, wparam, lparam);
}

HWND xui_win32_combo_create(HWND parent, HINSTANCE instance, RECT bounds, UINT id,
    DWORD window_style, bool fit_to_parent, xui_win32_combo_style style)
{
    if (GetWindowThreadProcessId(parent, NULL) != GetCurrentThreadId() ||
        style.radius < 0 || style.radius > INT_MAX / 2) return NULL;
    const DWORD flags = WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS;
    const HWND combo = CreateWindowExW(0, L"COMBOBOX", L"", flags | (window_style & WS_VSCROLL),
        bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top,
        parent, (HMENU)(UINT_PTR)id, instance, NULL);
    if (!combo) return NULL;
    if (!attach_combo(combo, style, fit_to_parent) || !SetWindowSubclass(parent, combo_parent_proc, 0, 0)) {
        DestroyWindow(combo);
        return NULL;
    }
    if (window_style & WS_VISIBLE) ShowWindow(combo, SW_SHOWNA);
    return combo;
}

typedef struct {
    HWND font_source, popup;
    const xui_win32_popup_menu_item *items;
    size_t count;
    xui_win32_popup_menu_style style;
    UINT dpi;
    HFONT font;
    bool marks;
} popup_menu;

static const xui_win32_popup_menu_item *popup_menu_find(const popup_menu *menu, ULONG_PTR data)
{
    for (size_t i = 0; i < menu->count; ++i) {
        if (data == (ULONG_PTR)&menu->items[i]) return &menu->items[i];
    }
    return NULL;
}

static LRESULT CALLBACK popup_menu_proc(HWND popup, UINT message, WPARAM wparam, LPARAM lparam,
                                        UINT_PTR id, DWORD_PTR context)
{
    popup_menu *menu = (popup_menu *)context;
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(popup, popup_menu_proc, id);
        menu->popup = NULL;
        return DefSubclassProc(popup, message, wparam, lparam);
    }
    const LRESULT result = DefSubclassProc(popup, message, wparam, lparam);
    _xui_win32_repaint_popup_outline(popup, message, wparam, lparam, GetDpiForWindow(popup), menu->style.frame);
    return result;
}

static void paint_popup_menu_item(const popup_menu *menu, const DRAWITEMSTRUCT *draw,
                                  const xui_win32_popup_menu_item *item)
{
    const int saved = SaveDC(draw->hDC);
    const HGDIOBJ previous = menu->font ? SelectObject(draw->hDC, menu->font) : NULL;
    const xui_win32_popup_menu_style style = menu->style;
    const xui_color background = style.frame.background;
    xui_win32_paint_rect(draw->hDC, draw->rcItem, background, background);
    if (!item->label) {
        RECT line = draw->rcItem;
        const int inset = MulDiv(9, menu->dpi, 96);
        line.left += inset;
        line.right -= inset;
        line.top = (line.top + line.bottom) / 2;
        line.bottom = line.top + larger(1, MulDiv(1, menu->dpi, 96));
        xui_win32_paint_rect(draw->hDC, line, style.frame.outline, style.frame.outline);
        if (previous) SelectObject(draw->hDC, previous);
        if (saved) RestoreDC(draw->hDC, saved);
        return;
    }
    if (!item->disabled && (draw->itemState & (ODS_SELECTED | ODS_CHECKED))) {
        RECT highlight = draw->rcItem;
        InflateRect(&highlight, -MulDiv(4, menu->dpi, 96), -MulDiv(2, menu->dpi, 96));
        const xui_color fill = draw->itemState & ODS_SELECTED ? style.selected : style.checked;
        xui_win32_paint_rounded_rect(draw->hDC, highlight, MulDiv(12, menu->dpi, 96), fill, fill);
    }
    RECT label = draw->rcItem;
    label.left += MulDiv(menu->marks ? 30 : 14, menu->dpi, 96);
    label.right -= MulDiv(14, menu->dpi, 96);
    xui_color ink = style.text;
    if (item->disabled) {
        ink.r = (ink.r + background.r) / 2;
        ink.g = (ink.g + background.g) / 2;
        ink.b = (ink.b + background.b) / 2;
    }
    if (draw->itemState & ODS_CHECKED) {
        RECT mark = draw->rcItem;
        mark.left += MulDiv(12, menu->dpi, 96);
        mark.right = label.left;
        xui_win32_paint_control_text(draw->hDC, menu->font_source, mark, L"\u2713", 1, ink, DT_LEFT);
    }
    /* Follow the Win32 label\tshortcut convention for owner-drawn menus. */
    const wchar_t *tab = wcschr(item->label, L'\t');
    if (tab) {
        SIZE hint = {0};
        GetTextExtentPoint32W(draw->hDC, tab + 1, lstrlenW(tab + 1), &hint);
        RECT right = label;
        right.left = right.right - hint.cx - MulDiv(3, menu->dpi, 96);
        label.right = right.left - MulDiv(8, menu->dpi, 96);
        xui_color muted = ink;
        muted.r = (3 * ink.r + background.r) / 4;
        muted.g = (3 * ink.g + background.g) / 4;
        muted.b = (3 * ink.b + background.b) / 4;
        xui_win32_paint_control_text(draw->hDC, menu->font_source, right, tab + 1, -1, muted, DT_LEFT);
    }
    xui_win32_paint_control_text(draw->hDC, menu->font_source, label, item->label,
        tab ? (int)(tab - item->label) : -1, ink, DT_LEFT);
    if (previous) SelectObject(draw->hDC, previous);
    if (saved) RestoreDC(draw->hDC, saved);
}

static SIZE popup_item_size(HWND owner, const popup_menu *menu, const xui_win32_popup_menu_item *item)
{
    if (!item->label) return (SIZE){0, MulDiv(8, menu->dpi, 96)};
    SIZE text = {0};
    HDC dc = GetDC(owner);
    if (dc) {
        const HGDIOBJ previous = menu->font ? SelectObject(dc, menu->font) : NULL;
        const wchar_t *tab = wcschr(item->label, L'\t');
        GetTextExtentPoint32W(dc, item->label, tab ? (int)(tab - item->label) : lstrlenW(item->label), &text);
        if (tab) {
            SIZE hint = {0};
            GetTextExtentPoint32W(dc, tab + 1, lstrlenW(tab + 1), &hint);
            text.cx += hint.cx + MulDiv(48, menu->dpi, 96);
            text.cy = larger(text.cy, hint.cy);
        }
        if (previous) SelectObject(dc, previous);
        ReleaseDC(owner, dc);
    }
    return (SIZE){larger(MulDiv(132, menu->dpi, 96), text.cx + MulDiv(menu->marks ? 44 : 28, menu->dpi, 96)),
        larger(MulDiv(32, menu->dpi, 96), text.cy + MulDiv(12, menu->dpi, 96))};
}

static LRESULT CALLBACK popup_menu_owner_proc(HWND owner, UINT message, WPARAM wparam, LPARAM lparam,
                                              UINT_PTR id, DWORD_PTR context)
{
    popup_menu *menu = (popup_menu *)context;
    if (message == WM_MEASUREITEM) {
        MEASUREITEMSTRUCT *measure = (MEASUREITEMSTRUCT *)lparam;
        const xui_win32_popup_menu_item *item = measure->CtlType == ODT_MENU ?
            popup_menu_find(menu, measure->itemData) : NULL;
        if (item) {
            const SIZE size = popup_item_size(owner, menu, item);
            measure->itemWidth = size.cx;
            measure->itemHeight = size.cy;
            return TRUE;
        }
    } else if (message == WM_DRAWITEM) {
        const DRAWITEMSTRUCT *draw = (const DRAWITEMSTRUCT *)lparam;
        const xui_win32_popup_menu_item *item = draw->CtlType == ODT_MENU ? popup_menu_find(menu, draw->itemData) : NULL;
        if (item) {
            paint_popup_menu_item(menu, draw, item);
            return TRUE;
        }
    } else if (message == WM_ENTERIDLE && wparam == MSGF_MENU && !menu->popup) {
        const HWND popup = (HWND)lparam;
        wchar_t name[12] = {0};
        if (GetWindowThreadProcessId(popup, NULL) == GetCurrentThreadId() &&
            GetClassNameW(popup, name, 12) && lstrcmpW(name, L"#32768") == 0 &&
            SetWindowSubclass(popup, popup_menu_proc, id, context)) {
            if (_xui_win32_round_popup(popup, GetDpiForWindow(popup), menu->style.frame.radius)) {
                menu->popup = popup;
                const COLORREF border = DWMWA_COLOR_NONE;
                DwmSetWindowAttribute(popup, DWMWA_BORDER_COLOR, &border, sizeof(border));
                RedrawWindow(popup, NULL, NULL, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
            } else {
                RemoveWindowSubclass(popup, popup_menu_proc, id);
            }
        }
    } else if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(owner, popup_menu_owner_proc, id);
    }
    return DefSubclassProc(owner, message, wparam, lparam);
}

bool _xui_win32_popup_menu_show(HWND owner, HWND font_source, POINT anchor, UINT flags,
    const POINT *field_top, const xui_win32_popup_menu_item *items, size_t count,
    xui_win32_popup_menu_style style, UINT *chosen)
{
    if (!items || !count) return false;
    *chosen = 0;
    bool shown = false;
    HFONT owned_font = NULL;
    const HBRUSH background = CreateSolidBrush(xui_win32_color(style.frame.background));
    const HMENU handle = CreatePopupMenu();
    if (!background || !handle) goto done;
    MENUINFO info = {0};
    info.cbSize = sizeof(info);
    info.fMask = MIM_BACKGROUND;
    info.hbrBack = background;
    if (!SetMenuInfo(handle, &info)) goto done;
    for (size_t i = 0; i < count; ++i) {
        const bool separator = items[i].label == NULL;
        if (!separator && !items[i].command) goto done;
        MENUITEMINFOW entry = {0};
        entry.cbSize = sizeof(entry);
        entry.fMask = MIIM_FTYPE | MIIM_ID | MIIM_DATA | MIIM_STRING | MIIM_STATE;
        entry.fType = separator ? MFT_OWNERDRAW | MFT_SEPARATOR : MFT_OWNERDRAW;
        entry.wID = separator ? 0 : items[i].command;
        entry.fState = items[i].checked ? MFS_CHECKED : MFS_UNCHECKED;
        if (separator || items[i].disabled) entry.fState |= MFS_DISABLED;
        entry.dwItemData = (ULONG_PTR)&items[i];
        entry.dwTypeData = (wchar_t*)items[i].label;
        if (!InsertMenuItemW(handle, (UINT)i, TRUE, &entry)) goto done;
    }
    popup_menu menu = {.font_source = font_source, .items = items, .count = count, .style = style,
        .dpi = GetDpiForWindow(owner), .font = GetWindowFont(font_source)};
    if (!menu.font) {
        NONCLIENTMETRICSW metrics = {.cbSize = sizeof(metrics)};
        if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, menu.dpi))
            owned_font = CreateFontIndirectW(&metrics.lfMenuFont);
        menu.font = owned_font ? owned_font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    }
    for (size_t i = 0; i < count; ++i) if (items[i].checked) { menu.marks = true; break; }
    RECT client;
    if (field_top && GetClientRect(owner, &client)) {
        MapWindowPoints(owner, NULL, (POINT *)&client, 2);
        MONITORINFO monitor = {.cbSize = sizeof(monitor)};
        if (GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor)) {
            client.top = larger(client.top, monitor.rcWork.top);
            client.bottom = smaller(client.bottom, monitor.rcWork.bottom);
        }
        int height = MulDiv(8, menu.dpi, 96);
        for (size_t i = 0; i < count; ++i)
            height += popup_item_size(owner, &menu, &items[i]).cy;
        if (height > client.bottom - anchor.y && height <= field_top->y - client.top) {
            anchor.y = field_top->y;
            flags |= TPM_BOTTOMALIGN;
        }
    }
    const UINT_PTR id = (UINT_PTR)&menu;
    if (!SetWindowSubclass(owner, popup_menu_owner_proc, id, id)) goto done;
    *chosen = TrackPopupMenuEx(handle, flags | TPM_RETURNCMD, anchor.x, anchor.y, owner, NULL);
    shown = true;
    RemoveWindowSubclass(owner, popup_menu_owner_proc, id);
    if (menu.popup) {
        RemoveWindowSubclass(menu.popup, popup_menu_proc, id);
        const COLORREF border = DWMWA_COLOR_DEFAULT;
        DwmSetWindowAttribute(menu.popup, DWMWA_BORDER_COLOR, &border, sizeof(border));
        SetWindowRgn(menu.popup, NULL, FALSE);
    }
done:
    if (owned_font) DeleteObject(owned_font);
    if (handle) DestroyMenu(handle);
    if (background) DeleteObject(background);
    return shown;
}

UINT xui_win32_popup_menu_show(HWND owner, HWND font_source, POINT anchor, UINT alignment,
    const xui_win32_popup_menu_item *items, size_t count, xui_win32_popup_menu_style style)
{
    UINT chosen = 0;
    _xui_win32_popup_menu_show(owner, font_source, anchor, alignment, NULL, items, count, style, &chosen);
    return chosen;
}

HWND xui_win32_create_tooltip(HWND owner, HWND control, HINSTANCE instance, const wchar_t *text)
{
    INITCOMMONCONTROLSEX common = {sizeof(common), ICC_BAR_CLASSES};
    if (!InitCommonControlsEx(&common)) return NULL;
    const HWND tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, NULL,
        WS_POPUP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        owner, NULL, instance, NULL);
    if (!tooltip) return NULL;
    TOOLINFOW tool = {0};
    tool.cbSize = TTTOOLINFOW_V2_SIZE;
    tool.hwnd = owner;
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.uId = (UINT_PTR)control;
    tool.lpszText = (wchar_t*)text;
    if (SendMessageW(tooltip, TTM_ADDTOOLW, 0, (LPARAM)&tool)) return tooltip;
    DestroyWindow(tooltip);
    return NULL;
}

struct xui_win32_edit_scrollbar {
    HWND editor, bar;
    xui_win32_scrollbar_colors colors;
    UINT dpi;
    int page, count, first, wheel_delta;
    float grab;
};

void xui_win32_edit_scrollbar_layout(xui_win32_edit_scrollbar *scrollbar)
{
    if (!scrollbar || !scrollbar->editor) return;
    scrollbar->dpi = GetDpiForWindow(scrollbar->editor);
    RECT area = {0};
    if (scrollbar->bar) {
        GetClientRect(scrollbar->editor, &area);
        const int width = larger(0L, area.right - 2);
        const int gutter = smaller(width, MulDiv(XUI_SCROLLBAR_GUTTER, scrollbar->dpi, 96));
        MoveWindow(scrollbar->bar, 1 + width - gutter, 1, gutter, larger(0L, area.bottom - 2), TRUE);
    }

    SendMessageW(scrollbar->editor, EM_GETRECT, 0, (LPARAM)&area);
    HDC dc = GetDC(scrollbar->editor);
    if (dc) {
        const HFONT font = GetWindowFont(scrollbar->editor);
        const HGDIOBJ old = font ? SelectObject(dc, font) : NULL;
        TEXTMETRICW metrics = {0};
        if (GetTextMetricsW(dc, &metrics) && metrics.tmHeight > 0) {
            scrollbar->page = larger(1L, (area.bottom - area.top) / metrics.tmHeight);
        }
        if (old) SelectObject(dc, old);
        ReleaseDC(scrollbar->editor, dc);
    }
    xui_win32_edit_scrollbar_sync(scrollbar);
}

void xui_win32_edit_scrollbar_sync(xui_win32_edit_scrollbar *scrollbar)
{
    if (!scrollbar || !scrollbar->editor) return;
    const int count = Edit_GetLineCount(scrollbar->editor);
    const int first = Edit_GetFirstVisibleLine(scrollbar->editor);
    const bool overflow = count > scrollbar->page;
    if (scrollbar->bar && (count != scrollbar->count || first != scrollbar->first))
        InvalidateRect(scrollbar->bar, NULL, FALSE);
    scrollbar->count = count;
    scrollbar->first = first;
    if (!scrollbar->bar) return;
    // RichEdit scrolls its child windows together with the text.
    RECT bounds;
    if (GetWindowRect(scrollbar->bar, &bounds)) {
        MapWindowPoints(NULL, scrollbar->editor, (POINT *)&bounds, 2);
        if (bounds.top != 1)
            SetWindowPos(scrollbar->bar, NULL, bounds.left, 1, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    const bool visible = (GetWindowLongW(scrollbar->bar, GWL_STYLE) & WS_VISIBLE) != 0;
    if (visible != overflow) {
        if (!overflow && GetCapture() == scrollbar->bar) ReleaseCapture();
        ShowWindow(scrollbar->bar, overflow ? SW_SHOWNA : SW_HIDE);
    }
}

static float scrollbar_scale(const xui_win32_edit_scrollbar *scrollbar) { return scrollbar->dpi / 96.0f; }
static int scrollbar_limit(const xui_win32_edit_scrollbar *scrollbar) { return larger(0, scrollbar->count - scrollbar->page); }

static xui_rect scrollbar_thumb(const xui_win32_edit_scrollbar *scrollbar, RECT area)
{
    const float factor = scrollbar_scale(scrollbar);
    return _xui_vertical_scrollbar_thumb((xui_rect){0, 0, area.right / factor, area.bottom / factor},
        (float)scrollbar->count, (float)scrollbar->page, (float)scrollbar->first);
}

static void scrollbar_paint(const xui_win32_edit_scrollbar *scrollbar, HDC dc)
{
    RECT area = {0};
    GetClientRect(scrollbar->bar, &area);
    const HBRUSH brush = (HBRUSH)GetStockObject(DC_BRUSH);
    SetDCBrushColor(dc, xui_win32_color(scrollbar->colors.track));
    FillRect(dc, &area, brush);

    const xui_rect slider = scrollbar_thumb(scrollbar, area);
    if (slider.height <= 0) return;
    const float factor = scrollbar_scale(scrollbar);
    const RECT pixels = {lroundf(slider.x * factor), lroundf(slider.y * factor),
        lroundf((slider.x + slider.width) * factor), lroundf((slider.y + slider.height) * factor)};
    SetDCBrushColor(dc, xui_win32_color(IsWindowEnabled(scrollbar->editor) ? scrollbar->colors.thumb : scrollbar->colors.disabled_thumb));
    FillRect(dc, &pixels, brush);
}

static void scrollbar_scroll_to(xui_win32_edit_scrollbar *scrollbar, int line)
{
    // RichEdit can mix fonts and partial lines. Let the control resolve the
    // endpoints instead of relying on the estimated number of visible lines.
    if (line <= 0 || line >= scrollbar_limit(scrollbar)) {
        SendMessageW(scrollbar->editor, WM_VSCROLL, line <= 0 ? SB_TOP : SB_BOTTOM, 0);
        xui_win32_edit_scrollbar_sync(scrollbar);
        return;
    }
    const int delta = smaller(larger(line, 0), scrollbar_limit(scrollbar)) - scrollbar->first;
    if (delta) SendMessageW(scrollbar->editor, EM_LINESCROLL, 0, delta);
}

static void scrollbar_wheel(xui_win32_edit_scrollbar *scrollbar, WPARAM wparam)
{
    if (!scrollbar_limit(scrollbar)) return;
    scrollbar->wheel_delta += GET_WHEEL_DELTA_WPARAM(wparam);
    const int steps = scrollbar->wheel_delta / WHEEL_DELTA;
    scrollbar->wheel_delta %= WHEEL_DELTA;
    if (!steps) return;
    UINT lines = 3;
    SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
    const int distance = lines == WHEEL_PAGESCROLL ? scrollbar->page : (int)(lines < (UINT)scrollbar->page ? lines : (UINT)scrollbar->page);
    scrollbar_scroll_to(scrollbar, scrollbar->first - steps * distance);
}

static void scrollbar_track(xui_win32_edit_scrollbar *scrollbar, int y)
{
    RECT area = {0};
    GetClientRect(scrollbar->bar, &area);
    const xui_rect slider = scrollbar_thumb(scrollbar, area);
    const float travel = area.bottom / scrollbar_scale(scrollbar) - slider.height;
    if (travel > 0) {
        const float fraction = (y / scrollbar_scale(scrollbar) - fminf(scrollbar->grab, slider.height)) / travel;
        scrollbar_scroll_to(scrollbar, lroundf(fminf(fmaxf(fraction, 0), 1) * scrollbar_limit(scrollbar)));
    }
}

static LRESULT CALLBACK scrollbar_editor_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR context)
{
    xui_win32_edit_scrollbar *scrollbar = (xui_win32_edit_scrollbar *)context;
    if (message == WM_NCDESTROY) {
        scrollbar->editor = NULL;
        RemoveWindowSubclass(window, scrollbar_editor_proc, id);
    }
    if (message == WM_MOUSEWHEEL) {
        RECT bounds = {0};
        GetWindowRect(window, &bounds);
        if (PtInRect(&bounds, (POINT){GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)})) {
            scrollbar_wheel(scrollbar, wparam);
            return 0;
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }
    const LRESULT result = DefSubclassProc(window, message, wparam, lparam);
    switch (message) {
    case WM_PAINT: case WM_KEYDOWN: case WM_SETTEXT: case EM_LINESCROLL: case EM_SCROLLCARET:
        xui_win32_edit_scrollbar_sync(scrollbar);
        break;
    case WM_ENABLE:
        if (scrollbar->bar) InvalidateRect(scrollbar->bar, NULL, FALSE);
        break;
    }
    return result;
}

static LRESULT CALLBACK scrollbar_bar_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR context)
{
    xui_win32_edit_scrollbar *scrollbar = (xui_win32_edit_scrollbar *)context;
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT state = {0};
        scrollbar_paint(scrollbar, BeginPaint(window, &state));
        EndPaint(window, &state);
        return 0;
    }
    case WM_PRINTCLIENT:
        scrollbar_paint(scrollbar, (HDC)wparam);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_LBUTTONDOWN: {
        RECT area = {0};
        GetClientRect(window, &area);
        const xui_rect slider = scrollbar_thumb(scrollbar, area);
        const float y = GET_Y_LPARAM(lparam) / scrollbar_scale(scrollbar);
        if (y >= slider.y && y < slider.y + slider.height) {
            scrollbar->grab = y - slider.y;
            SetCapture(window);
        } else {
            scrollbar_scroll_to(scrollbar, scrollbar->first + (y < slider.y ? -scrollbar->page : scrollbar->page));
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (GetCapture() == window) scrollbar_track(scrollbar, GET_Y_LPARAM(lparam));
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == window) {
            scrollbar_track(scrollbar, GET_Y_LPARAM(lparam));
            ReleaseCapture();
        }
        return 0;
    case WM_CANCELMODE:
        if (GetCapture() == window) ReleaseCapture();
        return 0;
    case WM_MOUSEWHEEL:
        scrollbar_wheel(scrollbar, wparam);
        return 0;
    case WM_NCDESTROY:
        scrollbar->bar = NULL;
        RemoveWindowSubclass(window, scrollbar_bar_proc, id);
        break;
    }
    return DefSubclassProc(window, message, wparam, lparam);
}

static xui_win32_edit_scrollbar *attach_scrollbar(HWND editor, HINSTANCE instance,
    const xui_win32_scrollbar_colors *colors)
{
    xui_win32_edit_scrollbar *scrollbar = calloc(1, sizeof(*scrollbar));
    if (!scrollbar) return NULL;
    scrollbar->editor = editor;
    scrollbar->dpi = 96;
    scrollbar->page = scrollbar->count = 1;
    if (colors) {
        scrollbar->colors = *colors;
        scrollbar->bar = CreateWindowExW(0, L"STATIC", NULL, WS_CHILD | SS_NOTIFY,
            0, 0, 0, 0, editor, NULL, instance, NULL);
        if (!scrollbar->bar || !SetWindowSubclass(scrollbar->bar, scrollbar_bar_proc, 0, (DWORD_PTR)scrollbar))
            goto failed;
    }
    if (!SetWindowSubclass(editor, scrollbar_editor_proc, 0, (DWORD_PTR)scrollbar)) goto failed;
    return scrollbar;
failed:
    if (scrollbar->bar) DestroyWindow(scrollbar->bar);
    free(scrollbar);
    return NULL;
}

xui_win32_edit_scrollbar *xui_win32_edit_scrollbar_create(HWND editor, HINSTANCE instance,
    xui_win32_scrollbar_colors colors)
{
    return attach_scrollbar(editor, instance, &colors);
}

xui_win32_edit_scrollbar *_xui_win32_edit_scrollbar_attach_wheel(HWND editor)
{
    return attach_scrollbar(editor, NULL, NULL);
}

void xui_win32_edit_scrollbar_destroy(xui_win32_edit_scrollbar *scrollbar)
{
    if (!scrollbar) return;
    if (scrollbar->editor) RemoveWindowSubclass(scrollbar->editor, scrollbar_editor_proc, 0);
    if (scrollbar->bar) DestroyWindow(scrollbar->bar);
    free(scrollbar);
}

void xui_win32_edit_scrollbar_set_colors(xui_win32_edit_scrollbar *scrollbar, xui_win32_scrollbar_colors colors)
{
    if (!scrollbar) return;
    scrollbar->colors = colors;
    if (scrollbar->bar) InvalidateRect(scrollbar->bar, NULL, FALSE);
}

HWND xui_win32_edit_scrollbar_window(const xui_win32_edit_scrollbar *scrollbar)
{
    return scrollbar ? scrollbar->bar : NULL;
}

// Dialogs and clipboard

static HRESULT run_path_dialog(HWND owner, const wchar_t *title, const wchar_t *initial_directory,
    const wchar_t *initial_name, bool directory, bool save, wchar_t **path)
{
    if (!path) return E_POINTER;
    *path = NULL;
    HRESULT status = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (FAILED(status)) return status;

    IFileDialog *dialog = NULL;
    IShellItem *selected = NULL;
    FILEOPENDIALOGOPTIONS flags = 0;
    const CLSID *class_id = save ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog;
    status = CoCreateInstance(class_id, NULL, CLSCTX_INPROC_SERVER, &IID_IFileDialog, (void **)&dialog);
    if (FAILED(status)) goto done;
    status = IFileDialog_GetOptions(dialog, &flags);
    if (FAILED(status)) goto done;
    flags |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_PATHMUSTEXIST |
        (save ? FOS_OVERWRITEPROMPT : directory ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST);
    status = IFileDialog_SetOptions(dialog, flags);
    if (SUCCEEDED(status) && title) status = IFileDialog_SetTitle(dialog, title);
    if (SUCCEEDED(status) && initial_name) status = IFileDialog_SetFileName(dialog, initial_name);
    if (FAILED(status)) goto done;
    if (initial_directory && *initial_directory) {
        IShellItem *folder = NULL;
        if (SUCCEEDED(SHCreateItemFromParsingName(initial_directory, NULL, &IID_IShellItem, (void **)&folder)))
            IFileDialog_SetFolder(dialog, folder);
        if (folder) IShellItem_Release(folder);
    }
    status = IFileDialog_Show(dialog, owner);
    if (status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
        status = S_FALSE;
        goto done;
    }
    if (SUCCEEDED(status)) status = IFileDialog_GetResult(dialog, &selected);
    if (SUCCEEDED(status)) status = IShellItem_GetDisplayName(selected, SIGDN_FILESYSPATH, path);
done:
    if (selected) IShellItem_Release(selected);
    if (dialog) IFileDialog_Release(dialog);
    CoUninitialize();
    return status;
}

HRESULT xui_win32_pick_path(HWND owner, const wchar_t *title, const wchar_t *initial_directory,
    bool directory, wchar_t **path)
{
    return run_path_dialog(owner, title, initial_directory, NULL, directory, false, path);
}

HRESULT xui_win32_save_path(HWND owner, const wchar_t *title, const wchar_t *initial_directory,
    const wchar_t *initial_name, wchar_t **path)
{
    return run_path_dialog(owner, title, initial_directory, initial_name, false, true, path);
}

wchar_t *xui_win32_copy_crlf(const wchar_t *text, size_t length, size_t *written)
{
    if (written) *written = 0;
    const size_t capacity = SIZE_MAX / sizeof(wchar_t);
    if (length >= capacity || (!text && length)) return NULL;
    size_t extra = 0;
    for (size_t i = 0; i < length; ++i) {
        if (text[i] == L'\n' && (!i || text[i - 1] != L'\r')) ++extra;
    }
    if (extra >= capacity - length) return NULL;
    wchar_t *lines = malloc((length + extra + 1) * sizeof(*lines));
    if (!lines) return NULL;
    size_t out = 0;
    for (size_t i = 0; i < length; ++i) {
        if (text[i] == L'\n' && (!i || text[i - 1] != L'\r')) lines[out++] = L'\r';
        lines[out++] = text[i];
    }
    lines[out] = L'\0';
    if (written) *written = out;
    return lines;
}

bool xui_win32_write_clipboard(HWND owner, const wchar_t *text)
{
    if (!owner || !text) return false;
    size_t length;
    wchar_t *lines = xui_win32_copy_crlf(text, wcslen(text), &length);
    if (!lines) return false;
    const size_t size = (length + 1) * sizeof(*lines);
    const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
    void *destination = memory ? GlobalLock(memory) : NULL;
    if (destination) {
        memcpy(destination, lines, size);
        GlobalUnlock(memory);
    }
    free(lines);
    if (!destination || !OpenClipboard(owner)) {
        if (memory) GlobalFree(memory);
        return false;
    }
    const bool copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
    CloseClipboard();
    if (!copied) GlobalFree(memory);
    return copied;
}

HRESULT xui_win32_read_clipboard(HWND owner, wchar_t **text)
{
    if (!owner || !text) return E_INVALIDARG;
    *text = NULL;
    if (!OpenClipboard(owner)) return E_FAIL;
    HRESULT result = S_FALSE;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        result = E_FAIL;
        const HANDLE memory = GetClipboardData(CF_UNICODETEXT);
        const wchar_t *source = memory ? GlobalLock(memory) : NULL;
        if (source) {
            const size_t capacity = GlobalSize(memory) / sizeof(*source);
            size_t length = 0;
            while (length < capacity && source[length]) ++length;
            if (length < capacity) {
                const size_t bytes = (length + 1) * sizeof(*source);
                *text = malloc(bytes);
                if (*text) memcpy(*text, source, bytes);
                result = *text ? S_OK : E_OUTOFMEMORY;
            }
            GlobalUnlock(memory);
        }
    }
    CloseClipboard();
    return result;
}

HRESULT xui_win32_copy_tree_selection(HWND owner, const xui_ui *ui, xui_widget_id tree)
{
    if (!owner) return E_INVALIDARG;
    char *selected = NULL;
    if (!xui_tree_read_selection(ui, tree, &selected)) return E_OUTOFMEMORY;
    if (!selected) return S_FALSE;
    wchar_t *text = xui_utf8_to_utf16_alloc(selected, strlen(selected));
    free(selected);
    if (!text) return E_UNEXPECTED;
    const bool copied = xui_win32_write_clipboard(owner, text);
    free(text);
    return copied ? S_OK : E_FAIL;
}

wchar_t *xui_win32_read_control_text(HWND control)
{
    const int length = GetWindowTextLengthW(control);
    if (length == INT_MAX) return NULL;
    wchar_t *text = malloc(((size_t)length + 1) * sizeof(*text));
    if (!text) return NULL;
    text[0] = L'\0';
    GetWindowTextW(control, text, length + 1);
    return text;
}

// Modal form

typedef struct {
    const xui_win32_form *form;
    const xui_win32_form_style *style;
    HFONT font, label_font;
    HBRUSH brush, edit_brush;
    bool ready;
} form_window;

static INT_PTR form_fail(HWND window)
{
    EndDialog(window, -1);
    return TRUE;
}

static HWND form_add_control(HWND window, HINSTANCE instance, HFONT font, UINT dpi,
    const wchar_t *kind, const wchar_t *value, DWORD flags, int id, int x, int y, int width, int height)
{
    const HWND child = CreateWindowExW(0, kind, value, WS_CHILD | WS_VISIBLE | flags,
        MulDiv(x, dpi, 96), MulDiv(y, dpi, 96), MulDiv(width, dpi, 96), MulDiv(height, dpi, 96),
        window, (HMENU)(INT_PTR)id, instance, NULL);
    if (child) SendMessageW(child, WM_SETFONT, (WPARAM)font, FALSE);
    return child;
}

static HFONT form_create_font(UINT dpi, const wchar_t *family)
{
    return CreateFontW(-MulDiv(14, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, family);
}

static int form_label_width(HWND window, const xui_win32_form *form, HFONT font, UINT dpi)
{
    int width = 120;
    HDC dc = GetDC(window);
    if (!dc) return width;
    HGDIOBJ previous = SelectObject(dc, font);
    for (size_t i = 0; i < form->field_count; ++i) {
        const wchar_t *label = form->fields[i].label;
        SIZE size;
        if (GetTextExtentPoint32W(dc, label, (int)wcslen(label), &size)) {
            const int logical = MulDiv(size.cx, 96, dpi) + 2;
            if (logical > width) width = logical;
        }
    }
    if (previous) SelectObject(dc, previous);
    ReleaseDC(window, dc);
    return width;
}

static HWND form_add_dropdown(HWND window, HINSTANCE instance, HFONT font, UINT dpi,
    const xui_win32_form_field *field, const xui_win32_form_style *style, int id, int x, int y)
{
    const xui_win32_combo_style combo_style = {
        .background = style->edit_frame.fill, .disabled_background = style->background,
        .outline = style->outline, .text = style->text, .disabled_text = style->outline,
        .selection = style->button_pressed, .focus = style->focus, .radius = 7,
    };
    const int left = MulDiv(x, dpi, 96), top = MulDiv(y, dpi, 96);
    const RECT bounds = {left, top, left + MulDiv(348, dpi, 96), top + MulDiv(field->height * 6, dpi, 96)};
    // Let the native popup extend past the dialog when the field is near its edge.
    const HWND combo = xui_win32_combo_create(window, instance, bounds, id, WS_VISIBLE | WS_VSCROLL, false, combo_style);
    if (!combo) return NULL;
    SendMessageW(combo, WM_SETFONT, (WPARAM)font, FALSE);
    LRESULT selected = 0;
    for (size_t i = 0; i < field->option_count; ++i) {
        const xui_win32_form_option *option = &field->options[i];
        LRESULT index = SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)option->label);
        if (index < 0) return NULL;
        if (field->value && wcscmp(field->value, option->value) == 0) selected = index;
    }
    const int height = MulDiv(field->height - 6, dpi, 96);
    const LRESULT row_height = SendMessageW(combo, CB_GETITEMHEIGHT, 0, 0);
    SendMessageW(combo, CB_SETITEMHEIGHT, 0, height > row_height ? height : row_height);
    SendMessageW(combo, CB_SETITEMHEIGHT, (WPARAM)-1, height);
    SendMessageW(combo, CB_SETCURSEL, selected, 0);
    return combo;
}

wchar_t *xui_win32_form_read_value(const xui_win32_form_field *field)
{
    if (!field || !field->control) return NULL;
    if (!field->options) return xui_win32_read_control_text(field->control);
    LRESULT selected = SendMessageW(field->control, CB_GETCURSEL, 0, 0);
    if (selected < 0 || (size_t)selected >= field->option_count) return NULL;
    return _wcsdup(field->options[selected].value);
}

bool xui_win32_set_frame_colors(HWND window, const xui_color *caption, const xui_color *text, const xui_color *border)
{
    const COLORREF caption_color = caption ? xui_win32_color(*caption) : DWMWA_COLOR_DEFAULT;
    const COLORREF text_color = text ? xui_win32_color(*text) : DWMWA_COLOR_DEFAULT;
    const COLORREF border_color = border ? xui_win32_color(*border) : DWMWA_COLOR_DEFAULT;
    const HRESULT caption_result = DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &caption_color, sizeof(caption_color));
    const HRESULT text_result = DwmSetWindowAttribute(window, DWMWA_TEXT_COLOR, &text_color, sizeof(text_color));
    const HRESULT border_result = DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &border_color, sizeof(border_color));
    return SUCCEEDED(caption_result) && SUCCEEDED(text_result) && SUCCEEDED(border_result);
}

static LRESULT CALLBACK form_preview_edit(HWND edit, UINT code, WPARAM wparam, LPARAM lparam,
    UINT_PTR id, DWORD_PTR data)
{
    const xui_win32_form *form = (const xui_win32_form *)data;
    if (code == WM_GETDLGCODE && lparam && ((const MSG *)lparam)->wParam == VK_RETURN)
        return DefSubclassProc(edit, code, wparam, lparam) | DLGC_WANTMESSAGE;
    if (code == WM_KEYDOWN && wparam == VK_RETURN) {
        form->preview(form->context, GetParent(edit), false);
        return 0;
    }
    if (code == WM_CHAR && wparam == L'\r') return 0;
    if (code == WM_NCDESTROY) RemoveWindowSubclass(edit, form_preview_edit, id);
    return DefSubclassProc(edit, code, wparam, lparam);
}

static INT_PTR form_initialize(HWND window, form_window *state)
{
    const xui_win32_form *form = state->form;
    const xui_win32_form_style *style = state->style;
    SetWindowTextW(window, form->title);
    xui_win32_set_frame_colors(window, &style->background, &style->heading, &style->outline);
    const UINT dpi = GetDpiForWindow(window);
    state->font = form_create_font(dpi, L"Segoe UI");
    state->label_font = form_create_font(dpi, L"Noto Sans SC");
    const HINSTANCE instance = GetModuleHandleW(NULL);
    const HFONT font = state->font ? state->font : (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    const HFONT label_font = state->label_font ? state->label_font : font;
    const int content = form->top_label_width;
    const int label_width = content ? 0 : form_label_width(window, form, label_font, dpi);
    const int extra_width = content ? content - 470 : label_width - 120;
    int y = 14, column = 0, row_height = 0;
    if (form->detail && *form->detail) {
        // Wrap long paths and allow scrolling or copying without editing the text.
        HWND detail = form_add_control(window, instance, label_font, dpi, L"EDIT", form->detail,
            ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL, 0, 14, y, 470 + extra_width, 80);
        if (!detail) return form_fail(window);
        const int lines = (int)SendMessageW(detail, EM_GETLINECOUNT, 0, 0);
        const int height = (lines > 8 ? 8 : lines) * 22 + 6;
        if (lines > 8) ShowScrollBar(detail, SB_VERT, TRUE);
        SetWindowPos(detail, NULL, 0, 0, MulDiv(470 + extra_width, dpi, 96), MulDiv(height, dpi, 96),
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        y += height + 10;
    }
    bool read_only = true;
    for (size_t i = 0; i < form->field_count; ++i) {
        xui_win32_form_field *field = &form->fields[i];
        const int left = 14 + column;
        const int width = field->next_column ? field->next_column - column - 16 : content - column;
        const int edit_left = content ? left : 136 + extra_width;
        const int edit_top = content ? y + 22 : y;
        if (!form_add_control(window, instance, label_font, dpi, L"STATIC", field->label,
                SS_CENTERIMAGE | SS_NOPREFIX, 0, left, y, content ? width : label_width, content ? 22 : 27))
            return form_fail(window);
        if (field->options) {
            field->control = form_add_dropdown(window, instance, label_font, dpi, field, style, 100 + (int)i,
                136 + extra_width, y);
            if (!field->control) return form_fail(window);
            read_only = false;
            y += field->height + 8;
            continue;
        }
        const wchar_t *value = field->value ? field->value : L"";
        wchar_t *multiline = NULL;
        if (field->style & ES_MULTILINE) {
            multiline = xui_win32_copy_crlf(value, wcslen(value), NULL);
            if (!multiline) return form_fail(window);
            value = multiline;
        }
        const bool locked = (field->style & ES_READONLY) != 0;
        if (!locked) read_only = false;
        const xui_win32_edit_spec spec = {field->label, value, NULL, WS_VISIBLE | field->style,
            100u + (UINT)i, locked ? 0u : (field->text_limit ? field->text_limit : 16384u), &style->edit_frame};
        const int edit_right = content ? left + width : (field->swatch ? 382 : 484) + extra_width;
        const RECT bounds = {MulDiv(edit_left, dpi, 96), MulDiv(edit_top, dpi, 96), MulDiv(edit_right, dpi, 96),
            MulDiv(edit_top + field->height, dpi, 96)};
        field->control = xui_win32_edit_create(window, instance, bounds, &spec);
        free(multiline);
        if (!field->control) return form_fail(window);
        SendMessageW(field->control, WM_SETFONT, (WPARAM)font, FALSE);
        if (form->preview && form->preview_on_enter && !locked && !(field->style & ES_MULTILINE) &&
                !SetWindowSubclass(field->control, form_preview_edit, 0, (DWORD_PTR)form))
            return form_fail(window);
        if (field->swatch) {
            field->swatch_control = form_add_control(window, instance, font, dpi, L"STATIC", L"", SS_OWNERDRAW,
                0, edit_right + 10, y + 3, 92, field->height - 6);
            if (!field->swatch_control) return form_fail(window);
            SetWindowLongPtrW(field->swatch_control, GWLP_USERDATA, (LONG_PTR)field->swatch);
        }
        if (field->height > row_height) row_height = field->height;
        column = field->next_column;
        if (!column) {
            y = edit_top + row_height + 8;
            row_height = 0;
        }
    }
    if (content) y += 6;
    const DWORD button = WS_TABSTOP | BS_OWNERDRAW;
    if (form->alternate && !form_add_control(window, instance, label_font, dpi, L"BUTTON", form->alternate, button,
            IDRETRY, 14, y, 110, 28)) return form_fail(window);
    if (form->apply && !form_add_control(window, instance, label_font, dpi, L"BUTTON", form->apply, button,
            IDYES, 136, y, 120, 28)) return form_fail(window);
    const bool show_cancel = form->show_cancel || !read_only;
    const HWND accept = form_add_control(window, instance, label_font, dpi, L"BUTTON", form->accept ? form->accept : L"OK",
        button, IDOK, (show_cancel ? 310 : 402) + extra_width, y, 82, 28);
    if (!accept || (show_cancel && !form_add_control(window, instance, label_font, dpi, L"BUTTON",
            form->cancel ? form->cancel : L"Cancel", button, IDCANCEL, 402 + extra_width, y, 82, 28))) return form_fail(window);
    const bool cancel = show_cancel && form->default_cancel;
    SendMessageW(window, DM_SETDEFID, cancel ? IDCANCEL : IDOK, 0);

    RECT bounds = {0, 0, MulDiv(498 + extra_width, dpi, 96), MulDiv(y + 42, dpi, 96)}, parent = {0};
    AdjustWindowRectExForDpi(&bounds, GetWindowLongW(window, GWL_STYLE), FALSE,
        GetWindowLongW(window, GWL_EXSTYLE), dpi);
    if (!GetWindowRect(GetParent(window), &parent)) SystemParametersInfoW(SPI_GETWORKAREA, 0, &parent, 0);
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    SetWindowPos(window, NULL, parent.left + (parent.right - parent.left - width) / 2,
        parent.top + (parent.bottom - parent.top - height) / 2, width, height, SWP_NOZORDER);
    state->ready = true;
    if (cancel) {
        SetFocus(GetDlgItem(window, IDCANCEL));
        return FALSE;
    }
    if (read_only) SetFocus(accept);
    return !read_only;
}

static INT_PTR form_paint_button(HWND window, const xui_win32_form_style *style, const DRAWITEMSTRUCT *item)
{
    if (item->CtlType != ODT_BUTTON) return FALSE;
    const xui_color fill = item->itemState & ODS_SELECTED ? style->button_pressed : style->button;
    const xui_color border = item->itemState & ODS_FOCUS ? style->focus : style->outline;
    xui_win32_paint_rect(item->hDC, item->rcItem, style->background, style->background);
    xui_win32_paint_rounded_rect(item->hDC, item->rcItem, MulDiv(8, GetDpiForWindow(window), 96), fill, border);
    wchar_t *label = xui_win32_read_control_text(item->hwndItem);
    if (label) {
        xui_win32_paint_control_text(item->hDC, item->hwndItem, item->rcItem, label, -1, style->heading, DT_CENTER);
        free(label);
    }
    return TRUE;
}

static INT_PTR form_command(HWND window, const form_window *state, WPARAM wparam)
{
    if (!state->ready) return FALSE;
    const xui_win32_form *form = state->form;
    if (((HIWORD(wparam) == EN_CHANGE && !form->preview_on_enter) ||
            (HIWORD(wparam) == CBN_SELCHANGE && LOWORD(wparam) >= 100))
        && form->preview) {
        form->preview(form->context, window, false);
        return TRUE;
    }
    const WORD id = LOWORD(wparam);
    if (id != IDOK && id != IDCANCEL && id != IDRETRY && id != IDYES) return FALSE;
    if (form->accessory && (id == IDYES || (id == IDRETRY && !form->alternate_closes))) {
        form->accessory(form->context, id);
        return TRUE;
    }
    if (id == IDOK) {
        if (form->preview) {
            if (!form->preview(form->context, window, true)) return TRUE;
        } else {
            for (size_t i = 0; i < form->field_count; ++i) {
                xui_win32_form_field *field = &form->fields[i];
                if (!field->options && (field->style & ES_READONLY)) continue;
                field->result = xui_win32_form_read_value(field);
                if (!field->result) return form_fail(window);
            }
        }
    }
    EndDialog(window, id);
    return TRUE;
}

static INT_PTR CALLBACK form_message(HWND window, UINT code, WPARAM wparam, LPARAM lparam)
{
    if (code == WM_INITDIALOG) {
        SetWindowLongPtrW(window, DWLP_USER, lparam);
        return form_initialize(window, (form_window *)lparam);
    }
    if (code == WM_CLOSE) {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    form_window *state = (form_window *)GetWindowLongPtrW(window, DWLP_USER);
    if (!state) return FALSE;
    if (code == WM_CTLCOLORDLG || code == WM_CTLCOLOREDIT || code == WM_CTLCOLORSTATIC) {
        const HDC dc = (HDC)wparam;
        // Read-only EDIT controls also send WM_CTLCOLORSTATIC.
        const bool edit = code == WM_CTLCOLOREDIT ||
            (code == WM_CTLCOLORSTATIC && edit_state((HWND)lparam));
        SetBkColor(dc, xui_win32_color(edit ? state->style->edit_frame.fill : state->style->background));
        SetTextColor(dc, xui_win32_color(state->style->text));
        return (INT_PTR)(edit ? state->edit_brush : state->brush);
    }
    if (code == WM_DRAWITEM) {
        const DRAWITEMSTRUCT *item = (const DRAWITEMSTRUCT *)lparam;
        if (item->CtlType == ODT_STATIC) {
            const xui_color *swatch = (const xui_color *)GetWindowLongPtrW(item->hwndItem, GWLP_USERDATA);
            if (!swatch) return FALSE;
            xui_win32_paint_rect(item->hDC, item->rcItem, *swatch, state->style->outline);
            return TRUE;
        }
        return form_paint_button(window, state->style, item);
    }
    if (code == WM_COMMAND) return form_command(window, state, wparam);
    return FALSE;
}

INT_PTR xui_win32_form_show(HWND parent, const xui_win32_form *form, const xui_win32_form_style *style)
{
    if (!form || !style || (!form->fields && form->field_count)) return -1;
    const int content = form->top_label_width;
    if (content && (content < 470 || content > SHRT_MAX - 28)) return -1;
    int height = 54, column = 0;
    bool valid = true;
    for (size_t i = 0; i < form->field_count; ++i) {
        xui_win32_form_field *field = &form->fields[i];
        if (content) {
            if (field->options || field->swatch) valid = false;
            if (field->next_column && (field->next_column <= column + 16 ||
                    field->next_column >= content || i + 1 == form->field_count)) valid = false;
            if (!column && height <= SHRT_MAX - 22) height += 22;
            column = field->next_column;
        } else if (field->next_column) valid = false;
        field->control = NULL;
        field->swatch_control = NULL;
        field->result = NULL;
        if (!field->label || !*field->label || field->height <= 0 || field->height > SHRT_MAX - height - 8)
            valid = false;
        else height += field->height + 8;
        if (field->swatch && (field->options || field->height <= 6)) valid = false;
        if (field->options) {
            if (!field->option_count || field->height <= 6) valid = false;
            for (size_t j = 0; j < field->option_count; ++j)
                if (!field->options[j].label || !field->options[j].value) valid = false;
        }
    }
    if (!valid) return -1;

    form_window state = {.form = form, .style = style, .brush = CreateSolidBrush(xui_win32_color(style->background))};
    if (!state.brush) return -1;
    state.edit_brush = CreateSolidBrush(xui_win32_color(style->edit_frame.fill));
    if (!state.edit_brush) {
        DeleteObject(state.brush);
        return -1;
    }
    struct form_dialog_template {
        DLGTEMPLATE dialog;
        WORD menu, window_class, title;
    };
    _Alignas(DWORD) struct form_dialog_template layout = {0};
    layout.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    layout.dialog.cx = 315;
    layout.dialog.cy = (short)(height / 2 + 10);
    /* Create the dialog and its controls at the monitor's DPI, including when
     * the caller dispatches events from a DPI-unaware thread context. */
    const DPI_AWARENESS_CONTEXT previous =
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const INT_PTR result = DialogBoxIndirectParamW(GetModuleHandleW(NULL), &layout.dialog, parent, form_message,
        (LPARAM)&state);
    if (previous) SetThreadDpiAwarenessContext(previous);
    for (size_t i = 0; i < form->field_count; ++i) {
        form->fields[i].control = NULL;
        form->fields[i].swatch_control = NULL;
        if (result != IDOK) {
            free(form->fields[i].result);
            form->fields[i].result = NULL;
        }
    }
    if (state.font) DeleteObject(state.font);
    if (state.label_font) DeleteObject(state.label_font);
    DeleteObject(state.edit_brush);
    DeleteObject(state.brush);
    return result;
}
