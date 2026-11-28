#include "win32_controls.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <memory>
#include <new>
#include <string>

void xui_win32_confirm(HWND owner, const wchar_t* title, xui_click_fn on_confirm, void* context)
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
        std::round(bounds.x * scale), std::round(bounds.y * scale),
        std::round(bounds.width * scale), std::round(bounds.height * scale)
    };
    for (double value : pixels) {
        if (!(value >= INT_MIN && value <= INT_MAX)) return false;
    }
    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
    if (sync_visibility) {
        flags |= pixels[2] > 0 && pixels[3] > 0 ? SWP_SHOWWINDOW :
            SWP_HIDEWINDOW | SWP_NOMOVE | SWP_NOSIZE;
    }
    return SetWindowPos(control, nullptr, static_cast<int>(pixels[0]), static_cast<int>(pixels[1]),
        static_cast<int>(pixels[2]), static_cast<int>(pixels[3]), flags) != FALSE;
}

bool xui_win32_sync_slot(HWND control, const xui_ui* ui, xui_widget_id slot, UINT dpi)
{
    xui_rect bounds{};
    xui_get_visible_bounds(ui, slot, &bounds);
    return xui_win32_place_control(control, bounds, dpi, true);
}

COLORREF xui_win32_color(xui_color color)
{
    return RGB(color.r, color.g, color.b);
}

void xui_win32_paint_rect(HDC dc, RECT bounds, xui_color fill, xui_color outline)
{
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, xui_win32_color(fill));
    FillRect(dc, &bounds, brush);
    SetDCBrushColor(dc, xui_win32_color(outline));
    FrameRect(dc, &bounds, brush);
}

void xui_win32_paint_rounded_rect(HDC dc, RECT bounds, int diameter, xui_color fill, xui_color outline)
{
    const auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, xui_win32_color(fill));
    SetDCPenColor(dc, xui_win32_color(outline));
    RoundRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom, diameter, diameter);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}

struct named_edit {
    std::wstring name;
    bool framed;
    xui_win32_edit_frame frame;
};

static void paint_edit_frame(HWND edit, HDC dc, const xui_win32_edit_frame& frame)
{
    RECT bounds{};
    if (!GetWindowRect(edit, &bounds)) return;
    OffsetRect(&bounds, -bounds.left, -bounds.top);
    const auto dpi = GetDpiForWindow(edit);
    const int horizontal = MulDiv(6, dpi, 96), vertical = MulDiv(4, dpi, 96);
    const auto saved = SaveDC(dc);
    if (!saved) return;
    // Leave the EDIT client and any native scrollbars to the system.
    ExcludeClipRect(dc, horizontal, vertical, bounds.right - horizontal, bounds.bottom - vertical);
    xui_win32_paint_rect(dc, bounds, frame.surround, frame.surround);
    xui_win32_paint_rounded_rect(dc, bounds, MulDiv(12, dpi, 96), frame.fill, frame.outline);
    RestoreDC(dc, saved);
}

static LRESULT CALLBACK named_edit_proc(HWND edit, UINT message, WPARAM wparam, LPARAM lparam,
                                        UINT_PTR id, DWORD_PTR context)
{
    auto* state = reinterpret_cast<named_edit*>(context);
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(edit, named_edit_proc, id);
        delete state;
        return DefSubclassProc(edit, message, wparam, lparam);
    }
    if (!state->framed) return DefSubclassProc(edit, message, wparam, lparam);
    if (message == WM_NCCALCSIZE) {
        auto& bounds = wparam ? reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam)->rgrc[0] :
            *reinterpret_cast<RECT*>(lparam);
        const auto dpi = GetDpiForWindow(edit);
        const auto horizontal = std::min(MulDiv(6, dpi, 96), static_cast<int>(bounds.right - bounds.left) / 2);
        const auto vertical = std::min(MulDiv(4, dpi, 96), static_cast<int>(bounds.bottom - bounds.top) / 2);
        InflateRect(&bounds, -horizontal, -vertical);
    }
    const auto result = DefSubclassProc(edit, message, wparam, lparam);
    if (message == WM_NCHITTEST && result != HTHSCROLL && result != HTVSCROLL) return HTCLIENT;
    if (message == WM_NCPAINT) {
        if (const auto dc = GetWindowDC(edit)) {
            paint_edit_frame(edit, dc, state->frame);
            ReleaseDC(edit, dc);
        }
    } else if (message == WM_PRINT && (lparam & PRF_NONCLIENT)) {
        paint_edit_frame(edit, reinterpret_cast<HDC>(wparam), state->frame);
    }
    return result;
}

static named_edit* edit_state(HWND edit)
{
    DWORD_PTR state = 0;
    return edit && GetWindowSubclass(edit, named_edit_proc, 0, &state) ? reinterpret_cast<named_edit*>(state) : nullptr;
}

HWND xui_win32_edit_find(HWND parent, const wchar_t* name)
{
    if (!parent || !name || !*name) return nullptr;
    for (auto child = GetWindow(parent, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (const auto state = edit_state(child); state && state->name == name) return child;
    }
    return nullptr;
}

HWND xui_win32_edit_create(HWND parent, HINSTANCE instance, RECT bounds, const xui_win32_edit_spec* spec)
{
    if (!parent || !spec || !spec->name || !*spec->name || xui_win32_edit_find(parent, spec->name)) return nullptr;
    try {
        auto state = std::make_unique<named_edit>(named_edit{spec->name, spec->frame != nullptr,
            spec->frame ? *spec->frame : xui_win32_edit_frame{}});
        const auto edit = CreateWindowExW(0, L"EDIT", spec->text, WS_CHILD | WS_TABSTOP | spec->style,
            bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top, parent,
            reinterpret_cast<HMENU>(static_cast<UINT_PTR>(spec->id)), instance, nullptr);
        if (!edit) return nullptr;
        if (!SetWindowSubclass(edit, named_edit_proc, 0, reinterpret_cast<DWORD_PTR>(state.get()))) {
            DestroyWindow(edit);
            return nullptr;
        }
        state.release();
        if (spec->frame) SetWindowPos(edit, nullptr, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        if (spec->text_limit) SendMessageW(edit, EM_SETLIMITTEXT, spec->text_limit, 0);
        if (spec->placeholder) SendMessageW(edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(spec->placeholder));
        return edit;
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

void xui_win32_edit_set_frame(HWND edit, xui_win32_edit_frame frame)
{
    if (const auto state = edit_state(edit); state && state->framed) {
        state->frame = frame;
        RedrawWindow(edit, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ERASE);
    }
}

void xui_win32_paint_icon_button(const DRAWITEMSTRUCT* item, xui_win32_icon_button_style style)
{
    xui_win32_paint_rect(item->hDC, item->rcItem, style.background, style.background);
    if (item->itemState & (ODS_DISABLED | ODS_GRAYED)) return;
    if (item->itemState & (ODS_SELECTED | ODS_FOCUS)) {
        const auto surface = item->itemState & ODS_SELECTED ? style.pressed : style.background;
        xui_win32_paint_rounded_rect(item->hDC, item->rcItem,
            MulDiv(12, GetDpiForWindow(item->hwndItem), 96), surface, style.outline);
    }
}

void xui_win32_paint_control_text(HDC dc, HWND control, RECT bounds, const wchar_t* text, int length,
                                  xui_color color, UINT alignment)
{
    const auto font = GetWindowFont(control);
    const auto previous = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, xui_win32_color(color));
    DrawTextW(dc, text, length, &bounds, alignment | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (previous) SelectObject(dc, previous);
}

void xui_win32_paint_three_marks(HDC dc, POINT center, int width, int height, int step, xui_color color)
{
    const LONG left = center.x - width / 2;
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, xui_win32_color(color));
    for (int i = -1; i <= 1; ++i) {
        const LONG top = center.y + i * step - height / 2;
        const RECT mark{left, top, left + width, top + height};
        FillRect(dc, &mark, brush);
    }
}

void xui_win32_paint_chevron(HDC dc, POINT center, int half_width, bool up, xui_color color)
{
    const int dy = (up ? -1 : 1) * (half_width / 2);
    const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCPenColor(dc, xui_win32_color(color));
    MoveToEx(dc, center.x - half_width, center.y - dy, nullptr);
    LineTo(dc, center.x, center.y + dy);
    LineTo(dc, center.x + half_width + 1, center.y - dy + (up ? 1 : -1));
    SelectObject(dc, pen);
}

static LRESULT CALLBACK close_button_proc(HWND button, UINT message, WPARAM wparam, LPARAM lparam,
                                          UINT_PTR id, DWORD_PTR hovered)
{
    if (message == WM_MOUSEMOVE) {
        RECT bounds{};
        GetClientRect(button, &bounds);
        // A pressed button captures the mouse and still receives moves outside its bounds.
        const bool inside = PtInRect(&bounds, {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)}) != FALSE;
        if (inside != (hovered != 0)) {
            SetWindowSubclass(button, close_button_proc, id, inside);
            if (inside) {
                TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, button, 0};
                TrackMouseEvent(&tracking);
            }
            InvalidateRect(button, nullptr, FALSE);
        }
    } else if (message == WM_MOUSELEAVE && hovered) {
        SetWindowSubclass(button, close_button_proc, id, 0);
        InvalidateRect(button, nullptr, FALSE);
    } else if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(button, close_button_proc, id);
    }
    return DefSubclassProc(button, message, wparam, lparam);
}

bool xui_win32_attach_close_button(HWND button)
{
    return SetWindowSubclass(button, close_button_proc, 0, 0) != FALSE;
}

void xui_win32_paint_close_button(const DRAWITEMSTRUCT* item, xui_win32_close_button_style style)
{
    const HWND button = item->hwndItem;
    const bool enabled = IsWindowEnabled(button) && !(item->itemState & ODS_DISABLED);
    DWORD_PTR hovered = 0;
    GetWindowSubclass(button, close_button_proc, 0, &hovered);
    const bool hot = enabled && hovered;
    const xui_color close_red{196, 43, 28, 255};
    const xui_color white{255, 255, 255, 255};
    const auto fill = hot ? close_red : (item->itemState & ODS_SELECTED) ? style.pressed : style.background;
    const auto ink = hot ? white : enabled ? style.text : style.disabled_text;
    xui_win32_paint_rect(item->hDC, item->rcItem, fill, fill);
    xui_win32_paint_control_text(item->hDC, button, item->rcItem, L"\u00d7", 1, ink, DT_CENTER);
    if (item->itemState & ODS_FOCUS) DrawFocusRect(item->hDC, &item->rcItem);
}

void xui_win32_fit_dropdown(HWND popup, HWND anchor, HWND host, WINDOWPOS* position)
{
    if (!position || !(position->flags & SWP_SHOWWINDOW)) return;
    RECT field{}, client{}, bounds{};
    if (!GetWindowRect(anchor, &field) || !GetClientRect(host, &client) || !GetWindowRect(popup, &bounds)) return;
    MapWindowPoints(host, nullptr, reinterpret_cast<POINT*>(&client), 2);
    const LONG height = position->flags & SWP_NOSIZE ? bounds.bottom - bounds.top : position->cy;
    const LONG below = client.bottom - field.bottom;
    const LONG above = field.top - client.top;
    if (height <= below || above <= below) return;
    position->cy = std::min(height, above);
    position->y = field.top - position->cy;
    if (position->flags & SWP_NOSIZE) position->cx = bounds.right - bounds.left;
    if (position->flags & SWP_NOMOVE) position->x = bounds.left;
    position->flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
}

static HRGN popup_region(int width, int height, int inset, UINT dpi, int radius)
{
    const int diameter = std::max(0, MulDiv(2 * radius, dpi, 96) - 2 * inset);
    // GDI rounded regions leave out the last right and bottom pixels at the nominal bounds.
    return CreateRoundRectRgn(inset, inset, width - inset + 1, height - inset + 1, diameter, diameter);
}

bool xui_win32_round_popup(HWND popup, UINT dpi, int radius)
{
    RECT bounds{};
    if (!GetWindowRect(popup, &bounds)) return false;
    const auto region = popup_region(bounds.right - bounds.left, bounds.bottom - bounds.top, 0, dpi, radius);
    if (!region) return false;
    if (SetWindowRgn(popup, region, TRUE)) return true;
    DeleteObject(region);
    return false;
}

void xui_win32_clip_popup_client(HWND popup, HDC dc, UINT dpi, int radius)
{
    RECT bounds{};
    POINT client{};
    if (!IsWindowVisible(popup) || !GetWindowRect(popup, &bounds) || !ClientToScreen(popup, &client)) return;
    const auto inside = popup_region(bounds.right - bounds.left, bounds.bottom - bounds.top,
        MulDiv(1, dpi, 96), dpi, radius);
    if (!inside) return;
    OffsetRgn(inside, bounds.left - client.x, bounds.top - client.y);
    ExtSelectClipRgn(dc, inside, RGN_AND);
    DeleteObject(inside);
}

static void paint_popup_outline(HWND popup, HDC dc, UINT dpi, xui_win32_popup_style style)
{
    RECT bounds{};
    if (!GetWindowRect(popup, &bounds)) return;
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    const int border = MulDiv(1, dpi, 96);
    if (width <= 2 * border || height <= 2 * border) return;

    const auto outer = popup_region(width, height, 0, dpi, style.radius);
    const auto inner = popup_region(width, height, border, dpi, style.radius);
    const auto background = CreateSolidBrush(xui_win32_color(style.background));
    const auto brush = CreateSolidBrush(xui_win32_color(style.outline));
    const int rim = MulDiv(3, dpi, 96);
    if (outer && background) FrameRgn(dc, outer, background, rim, rim);
    if (outer && inner && brush && CombineRgn(outer, outer, inner, RGN_DIFF) != ERROR) {
        FillRgn(dc, outer, brush);
    }
    if (outer) DeleteObject(outer);
    if (inner) DeleteObject(inner);
    if (background) DeleteObject(background);
    if (brush) DeleteObject(brush);
}

void xui_win32_repaint_popup_outline(HWND popup, UINT message, WPARAM wparam, LPARAM lparam, UINT dpi,
                                     xui_win32_popup_style style)
{
    if (message == WM_NCPAINT || message == WM_PAINT) {
        if (const HDC dc = GetWindowDC(popup)) {
            paint_popup_outline(popup, dc, dpi, style);
            ReleaseDC(popup, dc);
        }
    } else if (message == WM_PRINT && (lparam & PRF_NONCLIENT)) {
        paint_popup_outline(popup, reinterpret_cast<HDC>(wparam), dpi, style);
    }
}

struct popup_menu {
    HWND font_source, popup;
    const xui_win32_popup_menu_item* items;
    size_t count;
    xui_win32_popup_menu_style style;
    UINT dpi;

    const xui_win32_popup_menu_item* find(ULONG_PTR data) const
    {
        for (size_t i = 0; i < count; ++i) {
            if (data == reinterpret_cast<ULONG_PTR>(&items[i])) return &items[i];
        }
        return nullptr;
    }
};

static LRESULT CALLBACK popup_menu_proc(HWND popup, UINT message, WPARAM wparam, LPARAM lparam,
                                        UINT_PTR id, DWORD_PTR context)
{
    auto& menu = *reinterpret_cast<popup_menu*>(context);
    if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(popup, popup_menu_proc, id);
        menu.popup = nullptr;
        return DefSubclassProc(popup, message, wparam, lparam);
    }
    const auto result = DefSubclassProc(popup, message, wparam, lparam);
    xui_win32_repaint_popup_outline(popup, message, wparam, lparam, GetDpiForWindow(popup), menu.style.frame);
    return result;
}

static void paint_popup_menu_item(const popup_menu& menu, const DRAWITEMSTRUCT& draw,
                                  const xui_win32_popup_menu_item& item)
{
    const int saved = SaveDC(draw.hDC);
    const auto& style = menu.style;
    const auto background = style.frame.background;
    xui_win32_paint_rect(draw.hDC, draw.rcItem, background, background);
    if (draw.itemState & (ODS_SELECTED | ODS_CHECKED)) {
        RECT highlight = draw.rcItem;
        InflateRect(&highlight, -MulDiv(4, menu.dpi, 96), -MulDiv(2, menu.dpi, 96));
        const auto fill = draw.itemState & ODS_SELECTED ? style.selected : style.checked;
        xui_win32_paint_rounded_rect(draw.hDC, highlight, MulDiv(12, menu.dpi, 96), fill, fill);
    }
    RECT label = draw.rcItem;
    label.left += MulDiv(22, menu.dpi, 96);
    label.right -= MulDiv(12, menu.dpi, 96);
    if (draw.itemState & ODS_CHECKED) {
        RECT mark = draw.rcItem;
        mark.left += MulDiv(5, menu.dpi, 96);
        mark.right = label.left;
        xui_win32_paint_control_text(draw.hDC, menu.font_source, mark, L"\u2713", 1, style.text, DT_LEFT);
    }
    xui_win32_paint_control_text(draw.hDC, menu.font_source, label, item.label, -1, style.text, DT_LEFT);
    if (saved) RestoreDC(draw.hDC, saved);
}

static LRESULT CALLBACK popup_menu_owner_proc(HWND owner, UINT message, WPARAM wparam, LPARAM lparam,
                                              UINT_PTR id, DWORD_PTR context)
{
    auto& menu = *reinterpret_cast<popup_menu*>(context);
    if (message == WM_MEASUREITEM) {
        auto& measure = *reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
        if (const auto* item = measure.CtlType == ODT_MENU ? menu.find(measure.itemData) : nullptr) {
            SIZE text{};
            if (const HDC dc = GetDC(owner)) {
                const auto font = GetWindowFont(menu.font_source);
                const auto previous = font ? SelectObject(dc, font) : nullptr;
                GetTextExtentPoint32W(dc, item->label, lstrlenW(item->label), &text);
                if (previous) SelectObject(dc, previous);
                ReleaseDC(owner, dc);
            }
            measure.itemWidth = std::max<LONG>(MulDiv(112, menu.dpi, 96), text.cx + MulDiv(34, menu.dpi, 96));
            measure.itemHeight = std::max<LONG>(MulDiv(28, menu.dpi, 96), text.cy + MulDiv(10, menu.dpi, 96));
            return TRUE;
        }
    } else if (message == WM_DRAWITEM) {
        const auto& draw = *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
        if (const auto* item = draw.CtlType == ODT_MENU ? menu.find(draw.itemData) : nullptr) {
            paint_popup_menu_item(menu, draw, *item);
            return TRUE;
        }
    } else if (message == WM_ENTERIDLE && wparam == MSGF_MENU && !menu.popup) {
        const auto popup = reinterpret_cast<HWND>(lparam);
        wchar_t name[12]{};
        if (GetWindowThreadProcessId(popup, nullptr) == GetCurrentThreadId() &&
            GetClassNameW(popup, name, 12) && lstrcmpW(name, L"#32768") == 0 &&
            SetWindowSubclass(popup, popup_menu_proc, id, context)) {
            if (xui_win32_round_popup(popup, GetDpiForWindow(popup), menu.style.frame.radius)) {
                menu.popup = popup;
                const COLORREF border = DWMWA_COLOR_NONE;
                DwmSetWindowAttribute(popup, DWMWA_BORDER_COLOR, &border, sizeof(border));
                RedrawWindow(popup, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
            } else {
                RemoveWindowSubclass(popup, popup_menu_proc, id);
            }
        }
    } else if (message == WM_NCDESTROY) {
        RemoveWindowSubclass(owner, popup_menu_owner_proc, id);
    }
    return DefSubclassProc(owner, message, wparam, lparam);
}

UINT xui_win32_popup_menu_show(HWND owner, HWND font_source, POINT anchor, UINT alignment,
                              const xui_win32_popup_menu_item* items, size_t count,
                              xui_win32_popup_menu_style style)
{
    if (!items || !count) return 0;
    const std::unique_ptr<std::remove_pointer_t<HBRUSH>, decltype(&DeleteObject)>
        background(CreateSolidBrush(xui_win32_color(style.frame.background)), DeleteObject);
    const std::unique_ptr<std::remove_pointer_t<HMENU>, decltype(&DestroyMenu)> handle(CreatePopupMenu(), DestroyMenu);
    if (!background || !handle) return 0;
    MENUINFO info{};
    info.cbSize = sizeof(info);
    info.fMask = MIM_BACKGROUND;
    info.hbrBack = background.get();
    if (!SetMenuInfo(handle.get(), &info)) return 0;
    for (size_t i = 0; i < count; ++i) {
        if (!items[i].command || !items[i].label) return 0;
        MENUITEMINFOW entry{};
        entry.cbSize = sizeof(entry);
        entry.fMask = MIIM_FTYPE | MIIM_ID | MIIM_DATA | MIIM_STRING | MIIM_STATE;
        entry.fType = MFT_OWNERDRAW;
        entry.wID = items[i].command;
        entry.fState = items[i].checked ? MFS_CHECKED : MFS_UNCHECKED;
        entry.dwItemData = reinterpret_cast<ULONG_PTR>(&items[i]);
        entry.dwTypeData = const_cast<wchar_t*>(items[i].label);
        if (!InsertMenuItemW(handle.get(), static_cast<UINT>(i), TRUE, &entry)) return 0;
    }
    popup_menu menu{font_source, nullptr, items, count, style, GetDpiForWindow(owner)};
    const auto id = reinterpret_cast<UINT_PTR>(&menu);
    if (!SetWindowSubclass(owner, popup_menu_owner_proc, id, id)) return 0;
    const UINT chosen = TrackPopupMenu(handle.get(), alignment | TPM_RETURNCMD, anchor.x, anchor.y, 0, owner, nullptr);
    RemoveWindowSubclass(owner, popup_menu_owner_proc, id);
    if (menu.popup) {
        RemoveWindowSubclass(menu.popup, popup_menu_proc, id);
        const COLORREF border = DWMWA_COLOR_DEFAULT;
        DwmSetWindowAttribute(menu.popup, DWMWA_BORDER_COLOR, &border, sizeof(border));
        SetWindowRgn(menu.popup, nullptr, FALSE);
    }
    return chosen;
}

HWND xui_win32_create_tooltip(HWND owner, HWND control, HINSTANCE instance, const wchar_t* text)
{
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_BAR_CLASSES};
    if (!InitCommonControlsEx(&common)) return nullptr;
    const HWND tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        owner, nullptr, instance, nullptr);
    if (!tooltip) return nullptr;
    TOOLINFOW tool{};
    tool.cbSize = TTTOOLINFOW_V2_SIZE;
    tool.hwnd = owner;
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.uId = reinterpret_cast<UINT_PTR>(control);
    tool.lpszText = const_cast<wchar_t*>(text);
    if (SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool))) return tooltip;
    DestroyWindow(tooltip);
    return nullptr;
}

struct xui_win32_edit_scrollbar {
public:
    bool attach(HWND editor, HINSTANCE instance, xui_win32_scrollbar_colors colors)
    {
        editor_ = editor;
        colors_ = colors;
        bar_ = CreateWindowExW(0, L"STATIC", nullptr, WS_CHILD | SS_NOTIFY,
            0, 0, 0, 0, editor_, nullptr, instance, nullptr);
        if (!bar_) return false;
        const auto context = reinterpret_cast<DWORD_PTR>(this);
        return SetWindowSubclass(bar_, bar_proc, 0, context) &&
            SetWindowSubclass(editor_, editor_proc, 0, context);
    }

    ~xui_win32_edit_scrollbar()
    {
        if (editor_) RemoveWindowSubclass(editor_, editor_proc, 0);
        if (bar_) DestroyWindow(bar_);
    }

    void set_colors(xui_win32_scrollbar_colors colors)
    {
        colors_ = colors;
        if (bar_) InvalidateRect(bar_, nullptr, FALSE);
    }

    void layout()
    {
        if (!bar_) return;
        dpi_ = GetDpiForWindow(editor_);
        RECT area{};
        GetClientRect(editor_, &area);
        const int width = std::max(0L, area.right - 2);
        const int gutter = std::min(width, MulDiv(XUI_SCROLLBAR_GUTTER, dpi_, 96));
        MoveWindow(bar_, 1 + width - gutter, 1, gutter, std::max(0L, area.bottom - 2), TRUE);

        SendMessageW(editor_, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&area));
        if (const auto dc = GetDC(editor_)) {
            const auto font = GetWindowFont(editor_);
            const auto old = font ? SelectObject(dc, font) : nullptr;
            TEXTMETRICW metrics{};
            if (GetTextMetricsW(dc, &metrics) && metrics.tmHeight > 0) {
                page_ = std::max(1L, (area.bottom - area.top) / metrics.tmHeight);
            }
            if (old) SelectObject(dc, old);
            ReleaseDC(editor_, dc);
        }
        sync();
    }

    void sync()
    {
        if (!bar_) return;
        const int count = Edit_GetLineCount(editor_);
        const int first = Edit_GetFirstVisibleLine(editor_);
        const bool visible = (GetWindowLongW(bar_, GWL_STYLE) & WS_VISIBLE) != 0;
        const bool overflow = count > page_;
        if (count != count_ || first != first_) InvalidateRect(bar_, nullptr, FALSE);
        count_ = count;
        first_ = first;
        if (visible != overflow) {
            if (!overflow && GetCapture() == bar_) ReleaseCapture();
            ShowWindow(bar_, overflow ? SW_SHOWNA : SW_HIDE);
        }
    }

    HWND window() const { return bar_; }

private:
    float scale() const { return dpi_ / 96.0f; }
    int limit() const { return std::max(0, count_ - page_); }

    xui_rect thumb(RECT area) const
    {
        const float factor = scale();
        return xui_vertical_scrollbar_thumb({0, 0, area.right / factor, area.bottom / factor},
            static_cast<float>(count_), static_cast<float>(page_), static_cast<float>(first_));
    }

    void paint(HDC dc) const
    {
        RECT area{};
        GetClientRect(bar_, &area);
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, xui_win32_color(colors_.track));
        FillRect(dc, &area, brush);

        const auto slider = thumb(area);
        if (slider.height <= 0) return;
        const float factor = scale();
        const RECT pixels{std::lround(slider.x * factor), std::lround(slider.y * factor),
            std::lround((slider.x + slider.width) * factor), std::lround((slider.y + slider.height) * factor)};
        SetDCBrushColor(dc, xui_win32_color(IsWindowEnabled(editor_) ? colors_.thumb : colors_.disabled_thumb));
        FillRect(dc, &pixels, brush);
    }

    void scroll_to(int line)
    {
        const int delta = std::clamp(line, 0, limit()) - first_;
        if (delta) SendMessageW(editor_, EM_LINESCROLL, 0, delta);
    }

    void wheel(WPARAM wparam)
    {
        if (!limit()) return;
        wheel_delta_ += GET_WHEEL_DELTA_WPARAM(wparam);
        const int steps = wheel_delta_ / WHEEL_DELTA;
        wheel_delta_ %= WHEEL_DELTA;
        if (!steps) return;
        UINT lines = 3;
        SystemParametersInfoW(SPI_GETWHEELSCROLLLINES, 0, &lines, 0);
        const int distance = lines == WHEEL_PAGESCROLL ? page_ : static_cast<int>(std::min(lines, static_cast<UINT>(page_)));
        scroll_to(first_ - steps * distance);
    }

    void track(int y)
    {
        RECT area{};
        GetClientRect(bar_, &area);
        const auto slider = thumb(area);
        const float travel = area.bottom / scale() - slider.height;
        if (travel > 0) {
            const float fraction = (y / scale() - std::min(grab_, slider.height)) / travel;
            scroll_to(std::lround(std::clamp(fraction, 0.0f, 1.0f) * limit()));
        }
    }

    static LRESULT CALLBACK editor_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR context)
    {
        auto& scrollbar = *reinterpret_cast<xui_win32_edit_scrollbar*>(context);
        if (message == WM_NCDESTROY) {
            scrollbar.editor_ = nullptr;
            RemoveWindowSubclass(window, editor_proc, id);
        }
        if (message == WM_MOUSEWHEEL) {
            RECT bounds{};
            GetWindowRect(window, &bounds);
            if (PtInRect(&bounds, {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)})) {
                scrollbar.wheel(wparam);
                return 0;
            }
            return DefWindowProcW(window, message, wparam, lparam);
        }
        const auto result = DefSubclassProc(window, message, wparam, lparam);
        switch (message) {
        case WM_PAINT: case WM_KEYDOWN: case WM_SETTEXT: case EM_LINESCROLL: case EM_SCROLLCARET:
            scrollbar.sync();
            break;
        case WM_ENABLE:
            if (scrollbar.bar_) InvalidateRect(scrollbar.bar_, nullptr, FALSE);
            break;
        }
        return result;
    }

    static LRESULT CALLBACK bar_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR context)
    {
        auto& scrollbar = *reinterpret_cast<xui_win32_edit_scrollbar*>(context);
        switch (message) {
        case WM_PAINT: {
            PAINTSTRUCT state{};
            scrollbar.paint(BeginPaint(window, &state));
            EndPaint(window, &state);
            return 0;
        }
        case WM_PRINTCLIENT:
            scrollbar.paint(reinterpret_cast<HDC>(wparam));
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_LBUTTONDOWN: {
            RECT area{};
            GetClientRect(window, &area);
            const auto slider = scrollbar.thumb(area);
            const float y = GET_Y_LPARAM(lparam) / scrollbar.scale();
            if (y >= slider.y && y < slider.y + slider.height) {
                scrollbar.grab_ = y - slider.y;
                SetCapture(window);
            } else {
                scrollbar.scroll_to(scrollbar.first_ + (y < slider.y ? -scrollbar.page_ : scrollbar.page_));
            }
            return 0;
        }
        case WM_MOUSEMOVE:
            if (GetCapture() == window) scrollbar.track(GET_Y_LPARAM(lparam));
            return 0;
        case WM_LBUTTONUP:
            if (GetCapture() == window) {
                scrollbar.track(GET_Y_LPARAM(lparam));
                ReleaseCapture();
            }
            return 0;
        case WM_CANCELMODE:
            if (GetCapture() == window) ReleaseCapture();
            return 0;
        case WM_MOUSEWHEEL:
            scrollbar.wheel(wparam);
            return 0;
        case WM_NCDESTROY:
            scrollbar.bar_ = nullptr;
            RemoveWindowSubclass(window, bar_proc, id);
            break;
        }
        return DefSubclassProc(window, message, wparam, lparam);
    }

    HWND editor_ = nullptr;
    HWND bar_ = nullptr;
    xui_win32_scrollbar_colors colors_{};
    UINT dpi_ = 96;
    int page_ = 1, count_ = 1, first_ = 0, wheel_delta_ = 0;
    float grab_ = 0;
};

xui_win32_edit_scrollbar *xui_win32_edit_scrollbar_create(HWND editor, HINSTANCE instance,
                                                         xui_win32_scrollbar_colors colors)
{
    auto* scrollbar = new (std::nothrow) xui_win32_edit_scrollbar;
    if (scrollbar && scrollbar->attach(editor, instance, colors)) return scrollbar;
    delete scrollbar;
    return nullptr;
}

void xui_win32_edit_scrollbar_destroy(xui_win32_edit_scrollbar* scrollbar)
{
    delete scrollbar;
}

void xui_win32_edit_scrollbar_set_colors(xui_win32_edit_scrollbar* scrollbar, xui_win32_scrollbar_colors colors)
{
    if (scrollbar) scrollbar->set_colors(colors);
}

void xui_win32_edit_scrollbar_layout(xui_win32_edit_scrollbar* scrollbar)
{
    if (scrollbar) scrollbar->layout();
}

void xui_win32_edit_scrollbar_sync(xui_win32_edit_scrollbar* scrollbar)
{
    if (scrollbar) scrollbar->sync();
}

HWND xui_win32_edit_scrollbar_window(const xui_win32_edit_scrollbar* scrollbar)
{
    return scrollbar ? scrollbar->window() : nullptr;
}
