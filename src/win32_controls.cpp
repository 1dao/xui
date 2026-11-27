#include "win32_controls.h"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <new>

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
