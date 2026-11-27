#include "d3d11_renderer.h"
#include "chat_history.h"
#include "ui.hpp"
#include "win32_input.h"

#include <commctrl.h>
#include <commdlg.h>
#include <d2d1.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <shellapi.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <type_traits>

namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t window_class[] = L"xui.demo";
constexpr wchar_t settings_key[] = L"Software\\Codua\\xui";
constexpr wchar_t theme_value[] = L"Theme";
constexpr xui::Color background{20, 27, 39};
constexpr xui::Color foreground{239, 246, 255};
constexpr xui::Color secondary{169, 188, 211};
constexpr xui::ButtonStyle button_style{};
constexpr xui::TreeStyle tree_style{};

void check(HRESULT result, const char* operation)
{
    if (FAILED(result)) {
        char message[160];
        std::snprintf(message, sizeof(message), "%s failed (0x%08lX)", operation,
                      static_cast<unsigned long>(result));
        throw std::runtime_error(message);
    }
}

void verify(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

struct Pixels {
    UINT width;
    UINT height;
    float scale;
    std::vector<std::uint32_t> bgra;

    std::uint32_t rgb_at(xui::Point point) const
    {
        const auto x = static_cast<UINT>(point.x * scale);
        const auto y = static_cast<UINT>(point.y * scale);
        verify(x < width && y < height, "Pixel sample is outside the target");
        return bgra[static_cast<std::size_t>(y) * width + x] & 0x00FFFFFF;
    }
};

std::uint32_t rgb(xui::Color color)
{
    return (color.r << 16) | (color.g << 8) | color.b;
}

COLORREF native_color(xui_color color)
{
    return RGB(color.r, color.g, color.b);
}

codua_chat_theme load_chat_theme()
{
    DWORD theme = CODUA_THEME_DARK;
    DWORD size = sizeof(theme);
    if (RegGetValueW(HKEY_CURRENT_USER, settings_key, theme_value, RRF_RT_REG_DWORD, nullptr, &theme, &size) == ERROR_SUCCESS
        && theme < CODUA_THEME_COUNT) return static_cast<codua_chat_theme>(theme);
    return CODUA_THEME_CLASSIC;
}

void paint_control(HDC dc, const RECT& bounds, xui_color fill, xui_color outline)
{
    const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, native_color(fill));
    FillRect(dc, &bounds, brush);
    SetDCBrushColor(dc, native_color(outline));
    FrameRect(dc, &bounds, brush);
}

void paint_rounded_control(HDC dc, const RECT& bounds, int diameter, xui_color fill, xui_color outline)
{
    const auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, native_color(fill));
    SetDCPenColor(dc, native_color(outline));
    RoundRect(dc, bounds.left, bounds.top, bounds.right, bounds.bottom, diameter, diameter);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}

void paint_control_text(HDC dc, HWND control, RECT bounds, std::wstring_view text, xui_color color, UINT alignment)
{
    const auto font = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
    const auto previous = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, native_color(color));
    DrawTextW(dc, text.data(), static_cast<int>(text.size()), &bounds,
        alignment | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    if (previous) SelectObject(dc, previous);
}

std::wstring model_label(HWND combo, WPARAM index)
{
    const auto length = SendMessageW(combo, CB_GETLBTEXTLEN, index, 0);
    if (length == CB_ERR) return {};
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    const auto copied = SendMessageW(combo, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(text.data()));
    text.resize(copied == CB_ERR ? 0 : static_cast<size_t>(copied));
    return text;
}

void paint_model_field(HWND combo, HDC dc, std::wstring_view label, codua_chat_theme theme)
{
    const auto& colors = *codua_chat_colors(theme);
    const bool enabled = IsWindowEnabled(combo);
    const auto text = enabled ? colors.theme.tree.text : colors.disabled;
    const UINT dpi = GetDpiForWindow(combo);
    RECT bounds{};
    GetClientRect(combo, &bounds);
    const auto fill = enabled ? colors.field : colors.sidebar;
    paint_control(dc, bounds, colors.field, colors.field);
    paint_rounded_control(dc, bounds, MulDiv(12, dpi, 96), fill, colors.outline);
    const int center_x = bounds.right - MulDiv(12, dpi, 96);
    const int center_y = bounds.bottom / 2;
    const int half = MulDiv(4, dpi, 96);
    const auto pen = SelectObject(dc, GetStockObject(DC_PEN));
    SetDCPenColor(dc, native_color(text));
    MoveToEx(dc, center_x - half, center_y - half / 2, nullptr);
    LineTo(dc, center_x, center_y + half / 2);
    LineTo(dc, center_x + half + 1, center_y - half / 2 - 1);
    SelectObject(dc, pen);
    bounds.left += MulDiv(8, dpi, 96);
    bounds.right = center_x - 2 * half;
    paint_control_text(dc, combo, bounds, label, text, DT_LEFT);
}

struct ModelListContext {
    HWND combo;
    HWND list;
    const codua_chat_theme* theme;
};

HRGN rounded_popup_region(int width, int height, int inset, UINT dpi)
{
    const int diameter = MulDiv(12, dpi, 96) - 2 * inset;
    // GDI's rounded region otherwise stops a pixel before the right and bottom window edges.
    return CreateRoundRectRgn(inset, inset, width - inset + 1, height - inset + 1, diameter, diameter);
}

bool round_popup(HWND popup, UINT dpi)
{
    RECT bounds{};
    if (!GetWindowRect(popup, &bounds)) return false;
    const auto region = rounded_popup_region(bounds.right - bounds.left, bounds.bottom - bounds.top, 0, dpi);
    if (!region) return false;
    if (SetWindowRgn(popup, region, TRUE)) return true;
    DeleteObject(region);
    return false;
}

void clip_model_list_row(HWND list, HDC dc, UINT dpi)
{
    RECT popup{};
    POINT client{};
    if (!IsWindowVisible(list) || !GetWindowRect(list, &popup) || !ClientToScreen(list, &client)) return;
    const auto inside = rounded_popup_region(popup.right - popup.left, popup.bottom - popup.top,
        MulDiv(1, dpi, 96), dpi);
    if (!inside) return;
    OffsetRgn(inside, popup.left - client.x, popup.top - client.y);
    ExtSelectClipRgn(dc, inside, RGN_AND);
    DeleteObject(inside);
}

void paint_popup_outline(HWND popup, HDC dc, UINT dpi, const codua_chat_palette& colors)
{
    RECT bounds{};
    if (!GetWindowRect(popup, &bounds)) return;
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    const int border = MulDiv(1, dpi, 96);
    if (width <= 2 * border || height <= 2 * border) return;

    const auto outer = rounded_popup_region(width, height, 0, dpi);
    const auto inner = rounded_popup_region(width, height, border, dpi);
    const auto background = CreateSolidBrush(native_color(colors.field));
    const auto brush = CreateSolidBrush(native_color(colors.outline));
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

void repaint_popup_outline(HWND popup, UINT message, WPARAM wparam, LPARAM lparam,
                           UINT dpi, const codua_chat_palette& colors)
{
    if (message == WM_NCPAINT || message == WM_PAINT) {
        if (const HDC dc = GetWindowDC(popup)) {
            paint_popup_outline(popup, dc, dpi, colors);
            ReleaseDC(popup, dc);
        }
    } else if (message == WM_PRINT && (lparam & PRF_NONCLIENT)) {
        paint_popup_outline(popup, reinterpret_cast<HDC>(wparam), dpi, colors);
    }
}

LRESULT CALLBACK theme_menu_proc(HWND popup, UINT message, WPARAM wparam, LPARAM lparam,
                                 UINT_PTR id, DWORD_PTR context)
{
    if (message == WM_NCDESTROY) RemoveWindowSubclass(popup, theme_menu_proc, id);
    const auto result = DefSubclassProc(popup, message, wparam, lparam);
    const auto& colors = *codua_chat_colors(*reinterpret_cast<const codua_chat_theme*>(context));
    repaint_popup_outline(popup, message, wparam, lparam, GetDpiForWindow(popup), colors);
    return result;
}

LRESULT CALLBACK model_list_proc(HWND list, UINT message, WPARAM wparam, LPARAM lparam,
                                 UINT_PTR id, DWORD_PTR context)
{
    const auto& model_list = *reinterpret_cast<const ModelListContext*>(context);
    const HWND combo = model_list.combo;
    if (message == WM_NCDESTROY) RemoveWindowSubclass(list, model_list_proc, id);
    const auto& colors = *codua_chat_colors(*model_list.theme);
    if (message == WM_ERASEBKGND) {
        RECT bounds{};
        GetClientRect(list, &bounds);
        const auto dc = reinterpret_cast<HDC>(wparam);
        paint_control(dc, bounds, colors.field, colors.field);
        return 1;
    }
    if (message == WM_WINDOWPOSCHANGING) {
        auto& position = *reinterpret_cast<WINDOWPOS*>(lparam);
        if (position.flags & SWP_SHOWWINDOW) {
            RECT field{}, client{}, popup{};
            const HWND window = GetParent(combo);
            if (GetWindowRect(combo, &field) && GetClientRect(window, &client) && GetWindowRect(list, &popup)) {
                MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&client), 2);
                const LONG height = position.flags & SWP_NOSIZE ? popup.bottom - popup.top : position.cy;
                const LONG below = client.bottom - field.bottom;
                const LONG above = field.top - client.top;
                if (height > below && above > below) {
                    position.cy = std::min(height, above);
                    position.y = field.top - position.cy;
                    if (position.flags & SWP_NOSIZE) position.cx = popup.right - popup.left;
                    if (position.flags & SWP_NOMOVE) position.x = popup.left;
                    position.flags &= ~(SWP_NOMOVE | SWP_NOSIZE);
                }
            }
        }
    }
    const auto result = DefSubclassProc(list, message, wparam, lparam);
    if (message == WM_WINDOWPOSCHANGED) {
        const auto& position = *reinterpret_cast<const WINDOWPOS*>(lparam);
        if (position.flags & SWP_SHOWWINDOW) {
            round_popup(list, GetDpiForWindow(combo));
        } else if (position.flags & SWP_HIDEWINDOW) {
            SetWindowRgn(list, nullptr, FALSE);
        }
    }
    repaint_popup_outline(list, message, wparam, lparam, GetDpiForWindow(combo), colors);
    return result;
}

LRESULT CALLBACK model_field_proc(HWND combo, UINT message, WPARAM wparam, LPARAM lparam,
                                  UINT_PTR id, DWORD_PTR context)
{
    if (message == WM_NCDESTROY) RemoveWindowSubclass(combo, model_field_proc, id);
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT || message == WM_PRINTCLIENT) {
        try {
            const auto label = model_label(combo, SendMessageW(combo, CB_GETCURSEL, 0, 0));
            const auto theme = *reinterpret_cast<const codua_chat_theme*>(context);
            if (message == WM_PAINT) {
                PAINTSTRUCT paint{};
                paint_model_field(combo, BeginPaint(combo, &paint), label, theme);
                EndPaint(combo, &paint);
            } else {
                paint_model_field(combo, reinterpret_cast<HDC>(wparam), label, theme);
            }
            return 0;
        } catch (const std::bad_alloc&) {
            return DefSubclassProc(combo, message, wparam, lparam);
        }
    }
    const auto result = DefSubclassProc(combo, message, wparam, lparam);
    if (message == CB_SETCURSEL || message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_ENABLE) {
        InvalidateRect(combo, nullptr, FALSE);
    }
    return result;
}

class EditorScrollbar {
public:
    void attach(HWND editor, HINSTANCE instance, const codua_chat_theme& theme)
    {
        editor_ = editor;
        theme_ = &theme;
        bar_ = CreateWindowExW(0, L"STATIC", nullptr, WS_CHILD | SS_NOTIFY,
            0, 0, 0, 0, editor_, nullptr, instance, nullptr);
        verify(bar_ != nullptr, "Could not create the composer scrollbar");
        const auto context = reinterpret_cast<DWORD_PTR>(this);
        verify(SetWindowSubclass(bar_, bar_proc, 0, context) && SetWindowSubclass(editor_, editor_proc, 0, context),
            "Could not attach the composer scrollbar");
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
        const auto& colors = *codua_chat_colors(*theme_);
        const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
        SetDCBrushColor(dc, native_color(colors.field));
        FillRect(dc, &area, brush);

        const auto slider = thumb(area);
        if (slider.height <= 0) return;
        const float factor = scale();
        const RECT pixels{std::lround(slider.x * factor), std::lround(slider.y * factor),
            std::lround((slider.x + slider.width) * factor), std::lround((slider.y + slider.height) * factor)};
        SetDCBrushColor(dc, native_color(IsWindowEnabled(editor_) ? colors.theme.tree.indicator : colors.disabled));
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
        auto& scrollbar = *reinterpret_cast<EditorScrollbar*>(context);
        if (message == WM_NCDESTROY) RemoveWindowSubclass(window, editor_proc, id);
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
        auto& scrollbar = *reinterpret_cast<EditorScrollbar*>(context);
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
    const codua_chat_theme* theme_ = nullptr;
    UINT dpi_ = 96;
    int page_ = 1, count_ = 1, first_ = 0, wheel_delta_ = 0;
    float grab_ = 0;
};

std::wstring wide_text(std::string_view utf8)
{
    if (utf8.empty()) return {};
    const auto size = static_cast<int>(utf8.size());
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), size, nullptr, 0);
    verify(length > 0, "Invalid UTF-8 in xui data");
    std::wstring wide(length, L'\0');
    verify(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), size, wide.data(), length) == length,
        "Could not decode UTF-8");
    return wide;
}

std::string utf8_text(std::wstring_view wide)
{
    if (wide.empty()) return {};
    const auto size = static_cast<int>(wide.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), size,
        nullptr, 0, nullptr, nullptr);
    verify(bytes > 0, "Could not encode UTF-8");
    std::string text(bytes, '\0');
    verify(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), size,
        text.data(), bytes, nullptr, nullptr) == bytes, "Could not encode UTF-8");
    return text;
}

bool write_clipboard(HWND window, std::wstring_view text)
{
    std::wstring lines;
    for (wchar_t character : text) {
        if (character == L'\n' && (lines.empty() || lines.back() != L'\r')) lines.push_back(L'\r');
        lines.push_back(character);
    }
    const size_t size = (lines.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
    if (!memory) return false;
    auto* destination = GlobalLock(memory);
    if (!destination) {
        GlobalFree(memory);
        return false;
    }
    std::memcpy(destination, lines.c_str(), size);
    GlobalUnlock(memory);
    if (!OpenClipboard(window)) {
        GlobalFree(memory);
        return false;
    }
    const bool copied = EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, memory);
    CloseClipboard();
    if (!copied) GlobalFree(memory);
    return copied;
}

struct ChatPacket {
    codua_chat_packet value{};
    ChatPacket() = default;
    ChatPacket(const ChatPacket&) = delete;
    ChatPacket& operator=(const ChatPacket&) = delete;
    ~ChatPacket() { codua_chat_packet_dispose(&value); }
};

class Demo {
public:
    explicit Demo(bool self_test, std::filesystem::path history_path = {}, bool chat_test = false)
        : self_test_(self_test), chat_test_(chat_test), history_path_(std::move(history_path)), ui_(background)
    {
        if (!history_path_.empty()) {
            history_stop_path_ = history_path_;
            history_stop_path_ += L".stop";
            history_selection_path_ = history_path_;
            history_selection_path_ += L".select";
            history_preview_path_ = history_path_;
            history_preview_path_ += L".preview";
            history_stream_path_ = history_path_;
            history_stream_path_ += L".stream";
            history_cancel_path_ = history_path_;
            history_cancel_path_ += L".cancel";
            history_wrap_path_ = history_path_;
            history_wrap_path_ += L".wrap";
            std::ifstream input(history_path_, std::ios::binary);
            verify(static_cast<bool>(input), "Could not open the Codua history");
            const std::string bytes{std::istreambuf_iterator<char>(input), {}};
            ChatPacket decoded;
            verify(codua_chat_decode_catalog(bytes.data(), bytes.size(), &decoded.value) == CODUA_CHAT_PACKET_OK,
                "Invalid Codua history");
            replace_history(decoded.value.catalog);
            verify(codua_chat_build(&chat_, ui_.native_handle(), [](void* context) noexcept {
                auto& app = *static_cast<Demo*>(context);
                try {
                    app.chat_request(CODUA_CHAT_OPEN, "new");
                } catch (...) { app.chat_error_ = std::current_exception(); }
            }, [](void* context, const char* id, const char*) noexcept {
                auto& app = *static_cast<Demo*>(context);
                const std::string_view row(id);
                if (row.substr(0, 2) != "s:") return;
                try {
                    app.chat_request(CODUA_CHAT_OPEN, id + 2);
                } catch (...) { app.chat_error_ = std::current_exception(); }
            }, this), "Could not build shared chat controls");
            const codua_chat_transport transport{
                this,
                [](void* context, const char* id, const char* action, unsigned profile, const char* text) noexcept {
                    try {
                        return static_cast<Demo*>(context)->write_history_request(id, action, profile, text);
                    } catch (...) { return false; }
                },
                [](void* context) noexcept {
                    try {
                        std::ofstream stop(static_cast<Demo*>(context)->history_cancel_path_, std::ios::binary);
                        stop.close();
                        return static_cast<bool>(stop);
                    } catch (...) { return false; }
                },
            };
            session_.reset(codua_chat_session_create(ui_.native_handle(), &chat_, transport));
            verify(session_ != nullptr, "Could not create shared chat session");
            refresh_history_tree();
            return;
        }

        const auto panel = ui_.add_panel(xui::Ui::root, {24, 24, 272, 182}, {34, 45, 61});
        ui_.add_label(panel, {20, 14, 232, 36}, "xui 控件演示", 27, foreground);
        counter_ = ui_.add_label(panel, {20, 60, 232, 27}, "点击次数  0", 17, secondary);
        ui_.add_button(panel, {20, 108, 144, 42}, "增加一次", [this] {
            ui_.set_text(counter_, "点击次数  " + std::to_string(++clicks_));
        }, button_style);

        const auto history = ui_.add_panel(xui::Ui::root, {316, 24, 332, 256}, {34, 45, 61});
        ui_.add_label(history, {16, 8, 300, 32}, "历史会话", 20, foreground);
        selection_ = ui_.add_label(xui::Ui::root, {24, 225, 272, 32}, "请选择一个节点", 16, secondary);
        ui_.add_tree(history, {16, 48, 300, 192}, {
            {"work", "工作区", {
                {"planning", "项目计划", {{"requirements", "需求整理", {}}, {"review", "方案评审", {}}}},
                {"debug", "调试记录", {}},
                {"theme", "配色调整", {}},
                {"release", "发布检查", {}},
                {"feature", "功能迭代", {}},
                {"notes", "会议纪要", {}},
                {"search", "搜索索引", {}},
                {"tests", "测试记录", {}},
                {"archive", "归档会话", {}},
            }, true},
            {"personal", "个人项目", {{"journal", "开发日志", {}}, {"reading", "阅读笔记", {}}}},
        }, [this](std::string_view id, std::string_view label) {
            selected_node_ = id;
            ++selections_;
            ui_.set_text(selection_, "已选  " + std::string(label));
        }, tree_style);
    }

    ~Demo()
    {
        if (window_) {
            DestroyWindow(window_);
        }
        if (field_brush_) DeleteObject(field_brush_);
        if (search_brush_) DeleteObject(search_brush_);
        if (!history_wrap_path_.empty()) DeleteFileW(history_wrap_path_.c_str());
    }

    void initialize(HINSTANCE instance)
    {
        WNDCLASSW window_info{};
        window_info.style = CS_DBLCLKS;
        window_info.hInstance = instance;
        window_info.lpszClassName = window_class;
        window_info.lpfnWndProc = window_proc;
        window_info.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        verify(RegisterClassW(&window_info) != 0, "RegisterClassW failed");

        const bool history = !history_path_.empty();
        if (history && !self_test_) theme_ = load_chat_theme();
        const DWORD style = WS_OVERLAPPEDWINDOW | (history ? WS_CLIPCHILDREN : 0);
        const UINT dpi = GetDpiForSystem();
        RECT size{0, 0, MulDiv(history ? 1200 : 672, dpi, 96),
            MulDiv(history ? 876 : 304, dpi, 96)};
        if (history) {
            RECT work{};
            if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
                size.right = std::min(size.right, work.right - work.left);
                size.bottom = std::min(size.bottom, work.bottom - work.top);
            }
        } else {
            verify(AdjustWindowRectExForDpi(&size, style, FALSE, 0, dpi), "AdjustWindowRectExForDpi failed");
        }
        verify(CreateWindowExW(0, window_class, history ? L"Codua 历史会话" : L"xui", style, CW_USEDEFAULT, CW_USEDEFAULT,
            size.right - size.left, size.bottom - size.top, nullptr, nullptr, instance, this) != nullptr,
            "CreateWindowExW failed");
        if (history) {
            apply_chat_theme(theme_);
            const auto workspace = std::filesystem::current_path();
            verify(xui_set_text(ui_.native_handle(), chat_.workspace, utf8_text(workspace.filename().wstring()).c_str()),
                "Could not set the workspace name");
            const auto* specs = codua_chat_controls();
            for (std::size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
                controls_[i] = create_control(instance, static_cast<codua_chat_control>(i), specs[i]);
            }
            create_actions_tooltip(instance);
            editor_scrollbar_.attach(controls_[CODUA_EDITOR], instance, theme_);
            const size_t profiles = codua_chat_history_profile_count(history_.get());
            for (size_t i = 0; i < profiles; ++i) {
                const auto name = wide_text(codua_chat_history_profile(history_.get(), i));
                SendMessageW(controls_[CODUA_MODELS], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
            }
            SendMessageW(controls_[CODUA_MODELS], CB_SETCURSEL, 0, 0);
            sync_model_tab();
            layout_composer();
            sync_chat_controls();
            verify(SetTimer(window_, 1, 80, nullptr) != 0, "Could not monitor the Codua history window");
        }

        constexpr UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
        HRESULT result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
            nullptr, 0, D3D11_SDK_VERSION, device_.GetAddressOf(), nullptr, d3d_context_.GetAddressOf());
        if (FAILED(result)) {
            result = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                nullptr, 0, D3D11_SDK_VERSION, device_.ReleaseAndGetAddressOf(), nullptr,
                d3d_context_.ReleaseAndGetAddressOf());
        }
        check(result, "D3D11CreateDevice");

        ComPtr<IDXGIDevice> dxgi_device;
        check(device_.As(&dxgi_device), "Get DXGI device");
        ComPtr<IDXGIAdapter> adapter;
        check(dxgi_device->GetAdapter(adapter.GetAddressOf()), "Get DXGI adapter");
        ComPtr<IDXGIFactory2> factory;
        check(adapter->GetParent(IID_PPV_ARGS(factory.GetAddressOf())), "Get DXGI factory");

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        // The chat window mixes D3D rendering with native GDI child controls.
        // Use a blt swap chain so presenting the parent preserves those controls.
        desc.BufferCount = history ? 1 : 2;
        desc.SwapEffect = history ? DXGI_SWAP_EFFECT_DISCARD : DXGI_SWAP_EFFECT_FLIP_DISCARD;
        check(factory->CreateSwapChainForHwnd(device_.Get(), window_, &desc, nullptr, nullptr,
            swap_chain_.GetAddressOf()), "Create D3D11 swap chain");
        check(factory->MakeWindowAssociation(window_, DXGI_MWA_NO_ALT_ENTER), "Configure swap chain window");
        xui_d3d11_renderer* renderer = nullptr;
        check(xui_d3d11_create(dxgi_device.Get(), &renderer), "Initialize Direct2D and DirectWrite");
        renderer_.reset(renderer);
        if (session_) {
            const auto layout = xui_d3d11_wrapped_text_layout(renderer_.get());
            verify(xui_tree_set_text_layout(ui_.native_handle(), chat_.transcript, &layout),
                "Could not enable transcript wrapping and selection");
            std::ofstream wrap(history_wrap_path_, std::ios::binary);
            wrap << "user-bubbles\n";
            wrap.close();
            verify(static_cast<bool>(wrap), "Could not advertise transcript wrapping support");
        }
    }

    int run(int show)
    {
        ShowWindow(window_, show);
        MSG message{};
        BOOL result;
        while ((result = GetMessageW(&message, nullptr, 0, 0)) > 0) {
            if (dispatch_chat_shortcut(message)) continue;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        verify(result != -1, "GetMessageW failed");
        return static_cast<int>(message.wParam);
    }

    void run_self_test()
    {
        constexpr xui::Point button{48, 136};
        constexpr xui::Point outside{16, 12};
        const auto clip = ui_.add_panel(xui::Ui::root, {30, 218, 24, 24}, {24, 64, 31});
        ui_.add_panel(clip, {16, 0, 30, 24}, {178, 52, 48});

        auto before = capture();
        verify(before.rgb_at(outside) == rgb(background), "Background pixel mismatch");
        verify(before.rgb_at(button) == rgb(button_style.normal), "Button was not rendered");
        verify(before.rgb_at({50, 222}) == 0xB23430 && before.rgb_at({58, 222}) == rgb(background),
            "Child painting escaped its parent clip");
        unsigned text_pixels = 0;
        for (int y = 43; y < 68; ++y) {
            // Sample past the Latin prefix so it cannot satisfy the heading check.
            for (int x = 94; x < 225; ++x) {
                const auto color = before.rgb_at({static_cast<float>(x), static_cast<float>(y)});
                text_pixels += (color & 0x00FF0000) >= 0x00900000;
            }
        }
        verify(text_pixels > 100, "UTF-8 heading did not produce visible glyphs");

        send_pointer(WM_MOUSEMOVE, button);
        verify(capture().rgb_at(button) == rgb(button_style.hover), "Hover color mismatch");
        send_pointer(WM_LBUTTONDOWN, button);
        verify(capture().rgb_at(button) == rgb(button_style.pressed), "Pressed color mismatch");
        send_pointer(WM_MOUSEMOVE, outside);
        verify(capture().rgb_at(button) == rgb(button_style.normal), "Dragging outside left the button pressed");
        send_pointer(WM_LBUTTONUP, outside);
        verify(clicks_ == 0, "Releasing outside triggered the button");
        send_pointer(WM_LBUTTONDOWN, button);
        send_pointer(WM_LBUTTONUP, button);
        verify(clicks_ == 1, "Button click was not dispatched");

        const auto updated = capture();
        bool counter_changed = false;
        for (int y = 84; y < 111 && !counter_changed; ++y) {
            for (int x = 44; x < 170 && !counter_changed; ++x) {
                const xui::Point sample{static_cast<float>(x), static_cast<float>(y)};
                counter_changed = before.rgb_at(sample) != updated.rgb_at(sample);
            }
        }
        verify(counter_changed, "The updated counter did not reach the render target");

        RECT size{};
        GetWindowRect(window_, &size);
        verify(SetWindowPos(window_, nullptr, 0, 0, size.right - size.left + 48, size.bottom - size.top,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE), "Resize test window");
        const auto resized = capture();
        verify(resized.width == before.width + 48 && resized.rgb_at(button) == rgb(button_style.hover),
            "Drawing did not survive swap chain resize");
        check(swap_chain_->Present(0, 0), "Present resized swap chain");
        run_tree_self_test();
        run_input_self_test();
        run_capture_self_test();
    }

    int run_history_self_test()
    {
        DXGI_SWAP_CHAIN_DESC1 desc{};
        check(swap_chain_->GetDesc1(&desc), "Get chat swap chain description");
        verify(desc.SwapEffect == DXGI_SWAP_EFFECT_DISCARD && (GetWindowLongW(window_, GWL_STYLE) & WS_CLIPCHILDREN),
            "Chat rendering must preserve native child controls");
        verify(IsWindowEnabled(controls_[CODUA_EDITOR]) && IsWindowEnabled(controls_[CODUA_SEND]),
            "New chats must allow typing and sending before opening history");
        const auto editor = controls_[CODUA_EDITOR];
        const auto bar = editor_scrollbar_.window();
        const auto scrollbar_visible = [bar] { return (GetWindowLongW(bar, GWL_STYLE) & WS_VISIBLE) != 0; };
        verify(!scrollbar_visible(), "An empty editor must hide the scrollbar");
        std::wstring long_draft;
        for (int line = 0; line < 32; ++line) long_draft += L"草稿\r\n";
        SendMessageW(editor, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(long_draft.c_str()));
        verify(scrollbar_visible(), "The editor must show its scrollbar when the text overflows");
        verify(!(GetWindowLongW(editor, GWL_STYLE) & WS_VSCROLL), "The editor must use only its themed scrollbar");
        SendMessageW(editor, EM_LINESCROLL, 0, -Edit_GetFirstVisibleLine(editor));
        RECT gutter{};
        GetClientRect(bar, &gutter);
        SendMessageW(bar, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(gutter.right / 2, gutter.bottom - 1));
        verify(Edit_GetFirstVisibleLine(editor) > 0, "Clicking the scrollbar track must scroll the editor");
        const int first_line = Edit_GetFirstVisibleLine(editor);
        SendMessageW(editor, EM_SETSEL, 1, 4);
        const auto selection = SendMessageW(editor, EM_GETSEL, 0, 0);
        RECT initial_bounds[CODUA_CONTROL_COUNT]{};
        LONG initial_styles[CODUA_CONTROL_COUNT]{};
        for (size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
            verify(GetWindowRect(controls_[i], &initial_bounds[i]), "Could not read the control layout");
            initial_styles[i] = GetWindowLongW(controls_[i], GWL_STYLE);
        }
        for (const auto theme : {CODUA_THEME_LIGHT, CODUA_THEME_CLASSIC, CODUA_THEME_DARK}) {
            apply_chat_theme(theme);
            verify_chat_theme(theme);
            for (size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
                RECT bounds{};
                verify(GetWindowRect(controls_[i], &bounds) && EqualRect(&bounds, &initial_bounds[i]) &&
                    GetWindowLongW(controls_[i], GWL_STYLE) == initial_styles[i],
                    "Switching themes must preserve control positions and styles");
            }
            verify(control_text(editor) == long_draft && SendMessageW(editor, EM_GETSEL, 0, 0) == selection &&
                Edit_GetFirstVisibleLine(editor) == first_line && scrollbar_visible(),
                "Switching themes must preserve the composer text, selection and scroll");
        }
        SetWindowTextW(editor, L"");
        verify(!scrollbar_visible(), "Clearing the editor must hide the scrollbar");
        if (chat_test_) {
            for (const auto theme : {CODUA_THEME_LIGHT, CODUA_THEME_DARK, CODUA_THEME_CLASSIC}) {
                apply_chat_theme(theme);
                verify_model_list_placement();
            }
            test_theme_menu_ = true;
            verify(SetTimer(window_, 2, 600, nullptr) != 0, "Could not time the theme menu test");
            choose_chat_theme();
            KillTimer(window_, 2);
            test_theme_menu_ = false;
            verify(theme_menu_verified_, "The theme chooser must open with a rounded outline");
        }
        verify(control_text(controls_[CODUA_CLASSIC_TAB]) == model_label(controls_[CODUA_MODELS],
            SendMessageW(controls_[CODUA_MODELS], CB_GETCURSEL, 0, 0)), "The active tab must display the selected model");
        SendMessageW(controls_[CODUA_CLASSIC_SIDEBAR], BM_CLICK, 0, 0);
        verify(!sidebar_visible_ && !(GetWindowLongW(controls_[CODUA_SEARCH], GWL_STYLE) & WS_VISIBLE),
            "The title bar button must hide the history sidebar");
        SendMessageW(controls_[CODUA_CLASSIC_SIDEBAR], BM_CLICK, 0, 0);
        verify(sidebar_visible_ && (GetWindowLongW(controls_[CODUA_SEARCH], GWL_STYLE) & WS_VISIBLE),
            "The title bar button must restore the history sidebar");
        SendMessageW(controls_[CODUA_CLASSIC_COLLAPSE], BM_CLICK, 0, 0);
        verify(history_collapsed_, "The history disclosure button must collapse the groups");
        SendMessageW(controls_[CODUA_CLASSIC_COLLAPSE], BM_CLICK, 0, 0);
        verify(!history_collapsed_, "The history disclosure button must expand the groups");
        verify(welcome_visible_ && (GetWindowLongW(controls_[CODUA_START_PROJECT], GWL_STYLE) & WS_VISIBLE) &&
            !(GetWindowLongW(editor, GWL_STYLE) & WS_BORDER), "Classic layout must show the openers and a borderless editor");
        verify(!(GetWindowLongW(controls_[CODUA_SEARCH], GWL_STYLE) & WS_BORDER),
            "Classic search must let xui draw the frame");
        SendMessageW(controls_[CODUA_START_PROJECT], BM_CLICK, 0, 0);
        verify(control_text(editor) == L"请介绍当前项目的结构、主要模块和运行方式。" &&
            !*codua_chat_get_state(session_.get()).pending_id, "The starter must fill the draft without sending");
        apply_chat_theme(CODUA_THEME_DARK);
        verify(welcome_visible_ && (GetWindowLongW(controls_[CODUA_START_PROJECT], GWL_STYLE) & WS_VISIBLE) &&
            !(GetWindowLongW(editor, GWL_STYLE) & WS_BORDER), "The welcome layout must stay visible across themes");
        verify(!(GetWindowLongW(controls_[CODUA_SEARCH], GWL_STYLE) & WS_BORDER),
            "The search frame must stay rounded across themes");
        SetWindowTextW(editor, L"");
        verify(codua_chat_history_session_count(history_.get()) && draw(), "History test needs a saved conversation");
        if (chat_test_) {
            apply_chat_theme(CODUA_THEME_CLASSIC);
            verify(xui_tree_expand_all(ui_.native_handle(), chat_.history, false), "Could not collapse test history");
            const xui::Point folder_label{120, CODUA_HISTORY_TOP + 15};
            click(folder_label);
            send_pointer(WM_LBUTTONDBLCLK, folder_label);
            send_pointer(WM_LBUTTONUP, folder_label);
            click({120, CODUA_HISTORY_TOP + 45});
        } else {
            click({120, CODUA_HISTORY_TOP + 36});
        }
        verify(*codua_chat_get_state(session_.get()).pending_id, "History window did not request a conversation");
        return run(SW_HIDE);
    }

private:
    bool dispatch_chat_shortcut(const MSG& message)
    {
        if (!session_ || message.message != WM_KEYDOWN || !message.hwnd ||
            message.hwnd == ime_editor_ || (message.hwnd != window_ && !IsChild(window_, message.hwnd))) return false;
        xui_input_event event{};
        if (!xui_win32_key_event(message.message, message.wParam, message.lParam, &event)) return false;
        const auto state = codua_chat_get_state(session_.get());
        const bool handled = xui_dispatch_button_shortcut(&send_action_, &event, state.send == CODUA_CHAT_SEND_READY);
        if (auto error = std::exchange(chat_error_, {})) std::rethrow_exception(error);
        return handled;
    }

    static LRESULT CALLBACK chat_edit_proc(HWND control, UINT message, WPARAM wparam, LPARAM lparam,
                                          UINT_PTR id, DWORD_PTR context)
    {
        auto& app = *reinterpret_cast<Demo*>(context);
        if (message == WM_IME_STARTCOMPOSITION) {
            app.ime_editor_ = control;
        } else if (message == WM_IME_ENDCOMPOSITION || message == WM_KILLFOCUS || message == WM_NCDESTROY) {
            if (app.ime_editor_ == control) app.ime_editor_ = nullptr;
        }
        if (message == WM_NCDESTROY) RemoveWindowSubclass(control, chat_edit_proc, id);
        const auto result = DefSubclassProc(control, message, wparam, lparam);
        if (control == app.controls_[CODUA_EDITOR]) {
            if (message == WM_SETFOCUS || message == WM_KILLFOCUS) InvalidateRect(control, nullptr, TRUE);
            if ((message == WM_PAINT || message == WM_PRINTCLIENT) && GetFocus() != control &&
                GetWindowTextLengthW(control) == 0) {
                const HDC dc = message == WM_PAINT ? GetDC(control) : reinterpret_cast<HDC>(wparam);
                if (dc) {
                    RECT text{};
                    GetClientRect(control, &text);
                    text.left += MulDiv(8, GetDpiForWindow(control), 96);
                    text.bottom = MulDiv(27, GetDpiForWindow(control), 96);
                    paint_control_text(dc, control, text, L"问点什么，或描述一个任务…   @ 引用文件",
                        codua_chat_colors(app.theme_)->secondary, DT_LEFT);
                    if (message == WM_PAINT) ReleaseDC(control, dc);
                }
            }
        }
        return result;
    }

    static LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
    {
        if (message == WM_NCCREATE) {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
            auto* app = static_cast<Demo*>(create->lpCreateParams);
            app->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        }
        auto* app = reinterpret_cast<Demo*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (app) {
            try {
                return app->handle_message(message, wparam, lparam);
            } catch (const std::exception& error) {
                app->report_error(error.what());
                app->window_failed_ = true;
                PostQuitMessage(1);
                return 0;
            }
        }
        return DefWindowProcW(window, message, wparam, lparam);
    }

    LRESULT handle_message(UINT message, WPARAM wparam, LPARAM lparam)
    {
        LRESULT input_result = 0;
        const bool handled = xui_win32_input_message(&input_, window_, message, wparam, lparam,
            [](void* context, const xui_input_event* event) noexcept -> unsigned {
                auto& app = *static_cast<Demo*>(context);
                try {
                    return app.dispatch_window_input(*event);
                } catch (...) {
                    app.chat_error_ = std::current_exception();
                    return XUI_INPUT_HANDLED;
                }
            }, this, &input_result);
        if (auto error = std::exchange(chat_error_, {})) std::rethrow_exception(error);
        if (handled) return input_result;

        switch (message) {
        case WM_NCCALCSIZE:
            if (session_) {
                if (IsZoomed(window_)) {
                    MONITORINFO monitor{};
                    monitor.cbSize = sizeof(monitor);
                    auto& rect = wparam ? reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam)->rgrc[0] :
                        *reinterpret_cast<RECT*>(lparam);
                    if (GetMonitorInfoW(MonitorFromRect(&rect, MONITOR_DEFAULTTONEAREST), &monitor)) {
                        rect = monitor.rcWork;
                    }
                }
                return 0;
            }
            return DefWindowProcW(window_, message, wparam, lparam);
        case WM_NCHITTEST:
            if (session_) return classic_hit_test(lparam);
            return DefWindowProcW(window_, message, wparam, lparam);
        case WM_ENTERIDLE:
            if (wparam == MSGF_MENU && theme_menu_open_ && !theme_menu_window_) {
                const HWND popup = reinterpret_cast<HWND>(lparam);
                wchar_t name[12]{};
                if (GetWindowThreadProcessId(popup, nullptr) == GetCurrentThreadId() &&
                    GetClassNameW(popup, name, static_cast<int>(std::size(name))) &&
                    std::wstring_view(name) == L"#32768" &&
                    SetWindowSubclass(popup, theme_menu_proc, 0, reinterpret_cast<DWORD_PTR>(&theme_))) {
                    if (round_popup(popup, GetDpiForWindow(popup))) {
                        theme_menu_window_ = popup;
                        if (test_theme_menu_) {
                            RECT bounds{};
                            verify(GetWindowRect(popup, &bounds), "Could not inspect the theme menu");
                            const auto region = CreateRectRgn(0, 0, 0, 0);
                            theme_menu_verified_ = region && GetWindowRgn(popup, region) == COMPLEXREGION &&
                                !PtInRegion(region, 0, 0) &&
                                PtInRegion(region, (bounds.right - bounds.left) / 2, 0);
                            if (region) DeleteObject(region);
                            EndMenu();
                        }
                    } else {
                        RemoveWindowSubclass(popup, theme_menu_proc, 0);
                    }
                }
                return 0;
            }
            return DefWindowProcW(window_, message, wparam, lparam);
        case WM_ERASEBKGND:
            return 1;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORLISTBOX:
            if (field_brush_) {
                const auto& colors = *codua_chat_colors(theme_);
                const auto dc = reinterpret_cast<HDC>(wparam);
                const bool search = controls_[CODUA_SEARCH] && reinterpret_cast<HWND>(lparam) == controls_[CODUA_SEARCH];
                SetBkColor(dc, native_color(search ? colors.sidebar : colors.field));
                SetTextColor(dc, native_color(colors.theme.tree.text));
                return reinterpret_cast<LRESULT>(search ? search_brush_ : field_brush_);
            }
            return DefWindowProcW(window_, message, wparam, lparam);
        case WM_DRAWITEM: {
            const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
            if (field_brush_ && item.CtlType == ODT_MENU && item.itemData) {
                paint_chat_menu_item(item);
                return TRUE;
            }
            if (field_brush_ && paint_chat_control(item)) return TRUE;
            return DefWindowProcW(window_, message, wparam, lparam);
        }
        case WM_MEASUREITEM: {
            auto& item = *reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
            if (field_brush_ && item.CtlType == ODT_MENU && item.itemData) {
                const auto dpi = GetDpiForWindow(window_);
                item.itemWidth = MulDiv(classic_menu_ ? 222 : 112, dpi, 96);
                item.itemHeight = MulDiv(classic_menu_ ? 26 : 28, dpi, 96);
                return TRUE;
            }
            if (field_brush_ && item.CtlType == ODT_COMBOBOX) {
                item.itemHeight = MulDiv(26, GetDpiForWindow(window_), 96);
                return TRUE;
            }
            return DefWindowProcW(window_, message, wparam, lparam);
        }
        case WM_CONTEXTMENU:
            if (reinterpret_cast<HWND>(wparam) == window_ && session_ &&
                transcript_context_menu({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)})) return 0;
            return DefWindowProcW(window_, message, wparam, lparam);
        case WM_SIZE:
            if (controls_[CODUA_EDITOR]) layout_composer();
            InvalidateRect(window_, nullptr, FALSE);
            return 0;
        case WM_COMMAND:
            if (session_ && HIWORD(wparam) == BN_CLICKED &&
                handle_classic_command(reinterpret_cast<HWND>(lparam))) return 0;
            if (HIWORD(wparam) == BN_CLICKED && controls_[CODUA_START_PROJECT] && welcome_visible_) {
                for (int id = CODUA_START_PROJECT; id <= CODUA_START_DEBUG; ++id) {
                    if (reinterpret_cast<HWND>(lparam) != controls_[id]) continue;
                    insert_starter(id);
                    return 0;
                }
            }
            if (controls_[CODUA_MODELS] && reinterpret_cast<HWND>(lparam) == controls_[CODUA_MODELS]) {
                InvalidateRect(controls_[CODUA_MODELS], nullptr, FALSE);
                if (HIWORD(wparam) == CBN_SELCHANGE) sync_model_tab();
                return 0;
            }
            if (controls_[CODUA_SEND] && reinterpret_cast<HWND>(lparam) == controls_[CODUA_SEND] && HIWORD(wparam) == BN_CLICKED) {
                const auto state = codua_chat_get_state(session_.get());
                if (state.send == CODUA_CHAT_SEND_STOP) stop_prompt();
                else if (state.send == CODUA_CHAT_SEND_READY) xui_invoke_button_action(&send_action_);
                if (auto error = std::exchange(chat_error_, {})) std::rethrow_exception(error);
                return 0;
            }
            if (controls_[CODUA_SEARCH] && reinterpret_cast<HWND>(lparam) == controls_[CODUA_SEARCH] && HIWORD(wparam) == EN_CHANGE) {
                refresh_history_tree();
                return 0;
            }
            if (controls_[CODUA_EDITOR] && reinterpret_cast<HWND>(lparam) == controls_[CODUA_EDITOR] && HIWORD(wparam) == EN_CHANGE) {
                editor_scrollbar_.sync();
                return 0;
            }
            if (controls_[CODUA_ARCHIVE] && reinterpret_cast<HWND>(lparam) == controls_[CODUA_ARCHIVE] && HIWORD(wparam) == BN_CLICKED) {
                archive_view_ = !archive_view_;
                SetWindowTextW(controls_[CODUA_ARCHIVE], archive_view_ ? L"历史" : L"归档");
                refresh_history_tree();
                return 0;
            }
            if (controls_[CODUA_ACTIONS] && reinterpret_cast<HWND>(lparam) == controls_[CODUA_ACTIONS] && HIWORD(wparam) == BN_CLICKED) {
                history_actions();
                return 0;
            }
            if (controls_[CODUA_RENAME_SAVE] && reinterpret_cast<HWND>(lparam) == controls_[CODUA_RENAME_SAVE] && HIWORD(wparam) == BN_CLICKED) {
                save_rename();
                return 0;
            }
            if (controls_[CODUA_RENAME_CANCEL] && reinterpret_cast<HWND>(lparam) == controls_[CODUA_RENAME_CANCEL] && HIWORD(wparam) == BN_CLICKED) {
                show_rename(false);
                InvalidateRect(window_, nullptr, FALSE);
                return 0;
            }
            return DefWindowProcW(window_, message, wparam, lparam);
        case WM_GETMINMAXINFO:
            if (history_path_.empty()) {
                return DefWindowProcW(window_, message, wparam, lparam);
            }
            if (const UINT dpi = GetDpiForWindow(window_)) {
                auto* limits = reinterpret_cast<MINMAXINFO*>(lparam);
                limits->ptMinTrackSize.x = MulDiv(800, dpi, 96);
                limits->ptMinTrackSize.y = MulDiv(300, dpi, 96);
            }
            return 0;
        case WM_DPICHANGED: {
            const auto* suggested = reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(window_, nullptr, suggested->left, suggested->top,
                suggested->right - suggested->left, suggested->bottom - suggested->top,
                SWP_NOACTIVATE | SWP_NOZORDER);
            InvalidateRect(window_, nullptr, FALSE);
            return 0;
        }
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            BeginPaint(window_, &paint);
            EndPaint(window_, &paint);
            if (!window_failed_ && swap_chain_ && draw()) {
                check(swap_chain_->Present(1, 0), "Present D3D11 frame");
            }
            return 0;
        }
        case WM_TIMER:
            if (wparam == 2 && test_theme_menu_) {
                EndMenu();
                return 0;
            }
            if (!history_path_.empty()) {
                if (GetFileAttributesW(history_path_.c_str()) == INVALID_FILE_ATTRIBUTES
                    || GetFileAttributesW(history_stop_path_.c_str()) != INVALID_FILE_ATTRIBUTES) {
                    PostMessageW(window_, WM_CLOSE, 0, 0);
                } else {
                    const auto state = codua_chat_get_state(session_.get());
                    if (*state.pending_id && !receive_history_preview(false) &&
                        (state.send == CODUA_CHAT_SEND_STOP || state.send == CODUA_CHAT_SEND_STOPPING)) {
                        receive_history_preview(true);
                    }
                }
            }
            return 0;
        case WM_DESTROY:
            if (!history_path_.empty()) {
                KillTimer(window_, 1);
            }
            PostQuitMessage(0);
            return 0;
        case WM_NCDESTROY: {
            const auto window = window_;
            window_ = nullptr;
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            return DefWindowProcW(window, message, wparam, lparam);
        }
        default:
            return DefWindowProcW(window_, message, wparam, lparam);
        }
    }

    unsigned dispatch_window_input(const xui_input_event& event)
    {
        if (session_ && event.type == XUI_INPUT_KEY_DOWN && event.data.key.code == XUI_KEY_C &&
            event.modifiers == XUI_MOD_CONTROL && xui_focused_widget(ui_.native_handle()) == chat_.transcript) {
            if (event.data.key.repeat || copy_transcript()) return XUI_INPUT_HANDLED;
        }
        const auto result = ui_.dispatch_input(event);
        if (result & XUI_INPUT_REDRAW) InvalidateRect(window_, nullptr, FALSE);
        if (!(result & XUI_INPUT_HANDLED) && session_ && event.type == XUI_INPUT_KEY_DOWN &&
            event.data.key.code == XUI_KEY_ESCAPE) {
            PostMessageW(window_, WM_CLOSE, 0, 0);
            return result | XUI_INPUT_HANDLED;
        }
        return result;
    }

    bool copy_transcript()
    {
        const auto ui = ui_.native_handle();
        const size_t length = xui_tree_copy_text(ui, chat_.transcript, nullptr, 0);
        if (!length) return false;
        std::string selected(length, '\0');
        if (xui_tree_copy_text(ui, chat_.transcript, selected.data(), selected.size()) != length) return false;
        selected.pop_back();
        if (chat_test_) test_copied_text_ = std::move(selected);
        else if (!write_clipboard(window_, wide_text(selected))) MessageBeep(MB_ICONWARNING);
        return true;
    }

    bool transcript_context_menu(POINT screen)
    {
        RECT client{};
        if (!GetClientRect(window_, &client)) return false;
        const float scale = window_dpi() / 96.0f;
        const auto bounds = codua_chat_transcript_bounds(client.right / scale, client.bottom / scale, sidebar_visible_);
        if (screen.x == -1 && screen.y == -1) {
            if (xui_focused_widget(ui_.native_handle()) != chat_.transcript) return false;
            screen = {std::lround(bounds.x * scale), std::lround(bounds.y * scale)};
            if (!ClientToScreen(window_, &screen)) return false;
        } else {
            POINT local = screen;
            if (!ScreenToClient(window_, &local)) return false;
            const float x = local.x / scale, y = local.y / scale;
            if (!(x >= bounds.x && x < bounds.x + bounds.width && y >= bounds.y && y < bounds.y + bounds.height)) {
                return false;
            }
        }
        if (!xui_tree_copy_text(ui_.native_handle(), chat_.transcript, nullptr, 0)) return true;
        const auto command = show_chat_menu(screen, {L"复制"});
        if (command == 1) copy_transcript();
        return true;
    }

    void report_error(const char* message) const
    {
        std::fprintf(stderr, "%s\n", message);
        if (!self_test_ && history_path_.empty()) {
            MessageBoxA(window_, message, "xui", MB_OK | MB_ICONERROR);
        }
    }

    float window_dpi() const { return static_cast<float>(GetDpiForWindow(window_)); }

    void send_pointer(UINT message, xui::Point position)
    {
        const float scale = window_dpi() / 96.0f;
        SendMessageW(window_, message, 0,
            MAKELPARAM(std::lround(position.x * scale), std::lround(position.y * scale)));
        verify(!window_failed_, "Window message failed");
    }

    void click(xui::Point position)
    {
        send_pointer(WM_LBUTTONDOWN, position);
        send_pointer(WM_LBUTTONUP, position);
    }

    UINT show_chat_menu(POINT screen, std::initializer_list<const wchar_t*> labels, UINT alignment = TPM_LEFTALIGN,
                        UINT checked = 0, unsigned disabled = 0)
    {
        const std::unique_ptr<std::remove_pointer_t<HMENU>, decltype(&DestroyMenu)> menu(CreatePopupMenu(), DestroyMenu);
        if (!menu) return 0;
        MENUINFO info{};
        info.cbSize = sizeof(info);
        info.fMask = MIM_BACKGROUND;
        info.hbrBack = field_brush_;
        SetMenuInfo(menu.get(), &info);

        UINT index = 0;
        for (const auto label : labels) {
            MENUITEMINFOW entry{};
            entry.cbSize = sizeof(entry);
            entry.fMask = MIIM_FTYPE | MIIM_ID | MIIM_DATA | MIIM_STRING | MIIM_STATE;
            entry.fType = MFT_OWNERDRAW;
            entry.wID = index + 1;
            entry.fState = entry.wID == checked ? MFS_CHECKED : MFS_UNCHECKED;
            if (disabled & (1u << index)) entry.fState |= MFS_DISABLED;
            entry.dwItemData = reinterpret_cast<ULONG_PTR>(label);
            entry.dwTypeData = const_cast<wchar_t*>(label);
            if (!InsertMenuItemW(menu.get(), index++, TRUE, &entry)) return 0;
        }
        theme_menu_open_ = checked != 0;
        const UINT chosen = TrackPopupMenu(menu.get(), alignment | TPM_RETURNCMD, screen.x, screen.y, 0, window_, nullptr);
        theme_menu_open_ = false;
        if (const auto popup = std::exchange(theme_menu_window_, nullptr); IsWindow(popup)) {
            RemoveWindowSubclass(popup, theme_menu_proc, 0);
            SetWindowRgn(popup, nullptr, FALSE);
        }
        return chosen;
    }

    LRESULT classic_hit_test(LPARAM position) const
    {
        POINT point{GET_X_LPARAM(position), GET_Y_LPARAM(position)};
        ScreenToClient(window_, &point);
        RECT bounds{};
        GetClientRect(window_, &bounds);
        const int edge = MulDiv(6, GetDpiForWindow(window_), 96);
        if (!IsZoomed(window_)) {
            const bool left = point.x < edge, right = point.x >= bounds.right - edge;
            if (point.y < edge) return left ? HTTOPLEFT : right ? HTTOPRIGHT : HTTOP;
            if (point.y >= bounds.bottom - edge) return left ? HTBOTTOMLEFT : right ? HTBOTTOMRIGHT : HTBOTTOM;
            if (left || right) return left ? HTLEFT : HTRIGHT;
        }
        const int dpi = GetDpiForWindow(window_);
        if (point.y < MulDiv(CODUA_TITLE_HEIGHT, dpi, 96) && point.x >= MulDiv(46, dpi, 96) &&
            point.x < bounds.right - MulDiv(190, dpi, 96)) return HTCAPTION;
        return HTCLIENT;
    }

    void sync_model_tab()
    {
        const HWND model = controls_[CODUA_MODELS];
        auto name = model_label(model, SendMessageW(model, CB_GETCURSEL, 0, 0));
        if (name.empty()) name = L"选择模型";
        SetWindowTextW(controls_[CODUA_CLASSIC_TAB], name.c_str());
        InvalidateRect(controls_[CODUA_CLASSIC_TAB], nullptr, FALSE);
    }

    void append_file_reference()
    {
        if (!IsWindowEnabled(controls_[CODUA_EDITOR])) return;
        wchar_t filename[32768]{};
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = window_;
        dialog.lpstrFile = filename;
        dialog.nMaxFile = static_cast<DWORD>(std::size(filename));
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&dialog)) return;
        const auto relative = std::filesystem::path(filename).lexically_relative(std::filesystem::current_path());
        const auto quoted = L"@\"" + (relative.empty() ? std::wstring(filename) : relative.wstring()) + L"\" ";
        const HWND editor = controls_[CODUA_EDITOR];
        SetFocus(editor);
        SendMessageW(editor, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(quoted.c_str()));
    }

    void expand_classic_history()
    {
        history_collapsed_ = !history_collapsed_;
        verify(xui_tree_expand_all(ui_.native_handle(), chat_.history, !history_collapsed_),
            "Could not expand the chat history");
        SetWindowTextW(controls_[CODUA_CLASSIC_COLLAPSE], history_collapsed_ ? L"展开" : L"折叠");
        InvalidateRect(window_, nullptr, FALSE);
    }

    void classic_settings()
    {
        RECT button{}, window{};
        GetWindowRect(controls_[CODUA_CLASSIC_MENU], &button);
        GetWindowRect(window_, &window);
        classic_menu_ = true;
        const auto command = show_chat_menu({window.right - MulDiv(4, GetDpiForWindow(window_), 96), button.bottom},
            {L"工作区文件", L"模型设置", L"工具与 MCP", L"API 请求记录", L"外观设置"}, TPM_RIGHTALIGN, 0, 1u << 3);
        classic_menu_ = false;
        if (command == 1) {
            ShellExecuteW(window_, L"open", std::filesystem::current_path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (command == 2) {
            SetFocus(controls_[CODUA_MODELS]);
            SendMessageW(controls_[CODUA_MODELS], CB_SHOWDROPDOWN, TRUE, 0);
        } else if (command == 3) {
            const auto settings = std::filesystem::current_path() / L".mcp.json";
            if (std::filesystem::is_regular_file(settings)) {
                ShellExecuteW(window_, L"open", settings.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else {
                MessageBoxW(window_, L"当前工作区没有 .mcp.json。", L"工具与 MCP", MB_OK | MB_ICONINFORMATION);
            }
        } else if (command == 5) {
            choose_chat_theme();
        }
    }

    bool handle_classic_command(HWND control)
    {
        if (!control) return false;
        if (control == controls_[CODUA_CLASSIC_SIDEBAR]) {
            sidebar_visible_ = !sidebar_visible_;
            layout_composer();
            InvalidateRect(window_, nullptr, FALSE);
        } else if (control == controls_[CODUA_CLASSIC_MENU]) {
            classic_settings();
        } else if (control == controls_[CODUA_CLASSIC_MINIMIZE]) {
            ShowWindow(window_, SW_MINIMIZE);
        } else if (control == controls_[CODUA_CLASSIC_MAXIMIZE]) {
            ShowWindow(window_, IsZoomed(window_) ? SW_RESTORE : SW_MAXIMIZE);
        } else if (control == controls_[CODUA_CLASSIC_CLOSE]) {
            PostMessageW(window_, WM_CLOSE, 0, 0);
        } else if (control == controls_[CODUA_CLASSIC_TAB]) {
            SetFocus(controls_[CODUA_MODELS]);
            SendMessageW(controls_[CODUA_MODELS], CB_SHOWDROPDOWN, TRUE, 0);
        } else if (control == controls_[CODUA_CLASSIC_NEW_TAB]) {
            chat_request(CODUA_CHAT_OPEN, "new");
        } else if (control == controls_[CODUA_CLASSIC_COLLAPSE]) {
            expand_classic_history();
        } else if (control == controls_[CODUA_CLASSIC_ATTACH]) {
            append_file_reference();
        } else {
            return false;
        }
        return true;
    }

    bool paint_classic_button(const DRAWITEMSTRUCT& item) const
    {
        const HWND button = item.hwndItem;
        const auto& colors = *codua_chat_colors(theme_);
        const bool pressed = (item.itemState & ODS_SELECTED) != 0;
        const bool focused = (item.itemState & ODS_FOCUS) != 0;
        const bool enabled = (item.itemState & ODS_DISABLED) == 0;
        const bool sidebar_icon = button == controls_[CODUA_CLASSIC_SIDEBAR];
        const bool menu_icon = button == controls_[CODUA_CLASSIC_MENU];
        const bool active_tab = button == controls_[CODUA_CLASSIC_TAB];
        const bool history_toggle = button == controls_[CODUA_ARCHIVE];
        const bool actions_button = button == controls_[CODUA_ACTIONS];
        const bool capsule = active_tab || button == controls_[CODUA_SEND] ||
            button == controls_[CODUA_START_PROJECT] || button == controls_[CODUA_START_FEATURE] ||
            button == controls_[CODUA_START_DEBUG];
        const bool in_title = sidebar_icon || menu_icon ||
            button == controls_[CODUA_CLASSIC_MINIMIZE] || button == controls_[CODUA_CLASSIC_MAXIMIZE] ||
            button == controls_[CODUA_CLASSIC_CLOSE];
        const bool in_sidebar = history_toggle || button == controls_[CODUA_CLASSIC_COLLAPSE];
        if (!capsule && !in_title && !in_sidebar && !actions_button && button != controls_[CODUA_CLASSIC_NEW_TAB] &&
            button != controls_[CODUA_CLASSIC_ATTACH]) return false;

        const xui_color base = in_title ? colors.title : in_sidebar ? colors.sidebar :
            actions_button ? colors.background : colors.field;
        const bool round_history = history_toggle && (archive_view_ || pressed || focused);
        const auto fill = pressed && !capsule && !history_toggle && !actions_button ? colors.theme.tree.selected : base;
        paint_control(item.hDC, item.rcItem, fill, fill);
        RECT text = item.rcItem;
        const UINT dpi = GetDpiForWindow(button);
        if (capsule) {
            const auto surface = button == controls_[CODUA_SEND] && enabled ? colors.send :
                pressed ? colors.theme.tree.selected : colors.theme.tree.hover;
            paint_rounded_control(item.hDC, text, MulDiv(18, dpi, 96), surface,
                active_tab && focused ? colors.theme.tree.indicator : surface);
        } else if (round_history) {
            const auto surface = archive_view_ || pressed ? colors.theme.tree.selected : base;
            paint_rounded_control(item.hDC, text, MulDiv(12, dpi, 96), surface,
                focused ? colors.theme.tree.indicator : surface);
        } else if (actions_button) {
            const auto surface = pressed ? colors.theme.tree.selected : colors.field;
            paint_rounded_control(item.hDC, text, MulDiv(12, dpi, 96), surface, colors.outline);
            if (focused) {
                RECT focus = text;
                InflateRect(&focus, -MulDiv(4, dpi, 96), -MulDiv(3, dpi, 96));
                paint_rounded_control(item.hDC, focus, MulDiv(8, dpi, 96), surface, colors.theme.tree.indicator);
            }
        }
        if (active_tab) {
            RECT line = item.rcItem;
            line.left += MulDiv(6, dpi, 96);
            line.right -= MulDiv(6, dpi, 96);
            line.top = line.bottom - MulDiv(2, dpi, 96);
            paint_control(item.hDC, line, colors.heading, colors.heading);
            text.left += MulDiv(18, dpi, 96);
        }
        const auto ink = button == controls_[CODUA_SEND] && enabled ? colors.send_text : colors.heading;
        if (sidebar_icon || menu_icon || actions_button) {
            const int x = (text.left + text.right) / 2, y = (text.top + text.bottom) / 2;
            const int width = MulDiv(sidebar_icon ? 16 : actions_button ? 2 : 3, dpi, 96);
            const int height = MulDiv(sidebar_icon || actions_button ? 2 : 3, dpi, 96);
            const int step = MulDiv(actions_button ? 5 : 6, dpi, 96);
            const int left = x - width / 2;
            const auto brush = static_cast<HBRUSH>(GetStockObject(DC_BRUSH));
            SetDCBrushColor(item.hDC, native_color(enabled ? ink : colors.disabled));
            for (int i = -1; i <= 1; ++i) {
                const int top = y + i * step - height / 2;
                const RECT mark{left, top, left + width, top + height};
                FillRect(item.hDC, &mark, brush);
            }
        } else if (button == controls_[CODUA_SEND] && control_text(button) == L"⬆") {
            const int x = (text.left + text.right) / 2, y = (text.top + text.bottom) / 2;
            const int size = MulDiv(5, dpi, 96);
            const auto pen = SelectObject(item.hDC, GetStockObject(DC_PEN));
            SetDCPenColor(item.hDC, native_color(enabled ? ink : colors.disabled));
            MoveToEx(item.hDC, x - size, y + size / 2, nullptr);
            LineTo(item.hDC, x, y - size / 2);
            LineTo(item.hDC, x + size + 1, y + size / 2 + 1);
            SelectObject(item.hDC, pen);
        } else {
            paint_control_text(item.hDC, button, text, control_text(button), enabled ? ink : colors.disabled,
                active_tab ? DT_LEFT : DT_CENTER);
        }
        if (focused && !active_tab && !history_toggle && !actions_button) DrawFocusRect(item.hDC, &item.rcItem);
        return true;
    }

    void paint_chat_menu_item(const DRAWITEMSTRUCT& item) const
    {
        const auto& colors = *codua_chat_colors(theme_);
        const auto fill = item.itemState & ODS_SELECTED ? colors.theme.tree.selected : colors.field;
        const auto text = item.itemState & (ODS_DISABLED | ODS_GRAYED) ? colors.disabled : colors.theme.tree.text;
        const int saved = SaveDC(item.hDC);
        RECT label = item.rcItem;
        const auto dpi = GetDpiForWindow(window_);
        if (theme_menu_open_) {
            paint_control(item.hDC, item.rcItem, colors.field, colors.field);
            if (item.itemState & (ODS_SELECTED | ODS_CHECKED)) {
                RECT highlight = item.rcItem;
                InflateRect(&highlight, -MulDiv(4, dpi, 96), -MulDiv(2, dpi, 96));
                const auto surface = item.itemState & ODS_SELECTED ? fill : colors.theme.tree.hover;
                paint_rounded_control(item.hDC, highlight, MulDiv(12, dpi, 96), surface, surface);
            }
        } else {
            paint_control(item.hDC, item.rcItem, fill, fill);
        }
        if (classic_menu_) {
            RECT line = item.rcItem;
            line.right = line.left + MulDiv(3, dpi, 96);
            paint_control(item.hDC, line, colors.heading, colors.heading);
        }
        label.left += MulDiv(22, dpi, 96);
        label.right -= MulDiv(12, dpi, 96);
        if (item.itemState & ODS_CHECKED) {
            RECT mark = item.rcItem;
            mark.left += MulDiv(5, dpi, 96);
            mark.right = label.left;
            paint_control_text(item.hDC, controls_[CODUA_CLASSIC_MENU], mark, L"✓", text, DT_LEFT);
        }
        paint_control_text(item.hDC, controls_[CODUA_ACTIONS], label,
            reinterpret_cast<const wchar_t*>(item.itemData), text, DT_LEFT);
        if (saved) RestoreDC(item.hDC, saved);
    }

    bool paint_chat_control(const DRAWITEMSTRUCT& item) const
    {
        if (item.CtlType != ODT_BUTTON && item.CtlType != ODT_COMBOBOX) return false;
        const auto& colors = *codua_chat_colors(theme_);
        const bool enabled = IsWindowEnabled(item.hwndItem) && !(item.itemState & ODS_DISABLED);
        const bool focused = (item.itemState & ODS_FOCUS) != 0;
        RECT label_bounds = item.rcItem;
        const int saved = SaveDC(item.hDC);
        if (item.CtlType == ODT_BUTTON) {
            if (paint_classic_button(item)) {
                if (saved) RestoreDC(item.hDC, saved);
                return true;
            }
            const auto& action = colors.theme.button;
            const bool primary = item.hwndItem == controls_[CODUA_SEND] || item.hwndItem == controls_[CODUA_RENAME_SAVE];
            const bool pressed = (item.itemState & ODS_SELECTED) != 0;
            const bool starter = item.hwndItem == controls_[CODUA_START_PROJECT] ||
                item.hwndItem == controls_[CODUA_START_FEATURE] || item.hwndItem == controls_[CODUA_START_DEBUG];
            const auto fill = !enabled ? colors.sidebar :
                primary ? (pressed ? action.pressed : action.normal) :
                pressed ? colors.theme.tree.selected : starter ? colors.theme.tree.hover : colors.field;
            paint_control(item.hDC, item.rcItem, fill,
                focused ? colors.theme.tree.indicator : primary && enabled ? fill : colors.outline);
            InflateRect(&label_bounds, -4, 0);
            paint_control_text(item.hDC, item.hwndItem, label_bounds, control_text(item.hwndItem),
                enabled ? (primary ? action.text : colors.theme.tree.text) : colors.disabled, DT_CENTER);
        } else {
            const bool field = (item.itemState & ODS_COMBOBOXEDIT) != 0;
            const bool selected = !field && (item.itemState & ODS_SELECTED);
            const auto fill = selected ? colors.theme.tree.selected : colors.field;
            const auto outline = !field && focused ? colors.theme.tree.indicator : fill;
            const auto dpi = GetDpiForWindow(item.hwndItem);
            if (saved && !field) {
                clip_model_list_row(model_list_.list, item.hDC, dpi);
            }
            if (selected) {
                paint_control(item.hDC, item.rcItem, colors.field, colors.field);
                RECT highlight = item.rcItem;
                InflateRect(&highlight, -MulDiv(3, dpi, 96), -MulDiv(2, dpi, 96));
                paint_rounded_control(item.hDC, highlight, MulDiv(12, dpi, 96), fill, outline);
            } else {
                paint_control(item.hDC, item.rcItem, fill, outline);
            }
            label_bounds.left += MulDiv(field ? 6 : 8, dpi, 96);
            if (item.itemID != static_cast<UINT>(-1)) {
                paint_control_text(item.hDC, item.hwndItem, label_bounds, model_label(item.hwndItem, item.itemID),
                    enabled ? colors.theme.tree.text : colors.disabled, DT_LEFT);
            }
        }
        if (saved) RestoreDC(item.hDC, saved);
        return true;
    }

    void create_actions_tooltip(HINSTANCE instance)
    {
        INITCOMMONCONTROLSEX common{sizeof(common), ICC_BAR_CLASSES};
        verify(InitCommonControlsEx(&common), "Could not initialize tooltips");
        actions_tooltip_ = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
            WS_POPUP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            window_, nullptr, instance, nullptr);
        verify(actions_tooltip_ != nullptr, "Could not create the conversation actions tooltip");
        static wchar_t label[] = L"会话操作";
        TOOLINFOW tool{};
        tool.cbSize = TTTOOLINFOW_V2_SIZE;
        tool.hwnd = window_;
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.uId = reinterpret_cast<UINT_PTR>(controls_[CODUA_ACTIONS]);
        tool.lpszText = label;
        verify(SendMessageW(actions_tooltip_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool)),
            "Could not register the conversation actions tooltip");
    }

    HWND create_control(HINSTANCE instance, codua_chat_control id, const codua_control_spec& spec)
    {
        DWORD styles = WS_CHILD | WS_TABSTOP;
        if (spec.visible) styles |= WS_VISIBLE;
        const wchar_t* window_type = L"EDIT";
        switch (spec.kind) {
        case CODUA_FIELD:
            styles |= ES_AUTOHSCROLL;
            if (id != CODUA_SEARCH) styles |= WS_BORDER;
            break;
        case CODUA_MULTILINE:
            styles |= WS_CLIPCHILDREN | ES_MULTILINE | ES_AUTOVSCROLL;
            break;
        case CODUA_BUTTON:
            window_type = L"BUTTON";
            styles |= BS_OWNERDRAW;
            break;
        case CODUA_CHOICES:
            window_type = L"COMBOBOX";
            styles |= CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS;
            break;
        }
        const auto label = wide_text(spec.label);
        const HWND control = CreateWindowExW(0, window_type, label.c_str(), styles,
            0, 0, 0, 0, window_, nullptr, instance, nullptr);
        verify(control, "Could not create a chat control");
        if (spec.kind == CODUA_CHOICES) {
            verify(SetWindowSubclass(control, model_field_proc, 0, reinterpret_cast<DWORD_PTR>(&theme_)),
                "Could not style the model field");
            COMBOBOXINFO info{};
            info.cbSize = sizeof(info);
            verify(GetComboBoxInfo(control, &info), "Could not find the model list");
            model_list_ = {control, info.hwndList, &theme_};
            verify(SetWindowSubclass(info.hwndList, model_list_proc, 0, reinterpret_cast<DWORD_PTR>(&model_list_)),
                "Could not place the model list");
        }
        if (spec.kind == CODUA_FIELD || spec.kind == CODUA_MULTILINE) {
            verify(SetWindowSubclass(control, chat_edit_proc, 0, reinterpret_cast<DWORD_PTR>(this)),
                "Could not track IME composition");
        }
        SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        if (spec.text_limit) SendMessageW(control, EM_SETLIMITTEXT, spec.text_limit, 0);
        if (spec.placeholder) {
            const auto placeholder = wide_text(spec.placeholder);
            SendMessageW(control, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(placeholder.c_str()));
        }
        EnableWindow(control, spec.enabled);
        return control;
    }

    void layout_composer()
    {
        RECT client{};
        GetClientRect(window_, &client);
        const float scale = window_dpi() / 96.0f;
        xui_rect bounds[CODUA_CONTROL_COUNT]{};
        welcome_visible_ = show_welcome();
        codua_chat_layout(&chat_, ui_.native_handle(), client.right / scale, client.bottom / scale, bounds,
            welcome_visible_, sidebar_visible_);
        const auto pixel = [scale](float value) { return static_cast<int>(std::lround(value * scale)); };
        for (std::size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
            const auto& box = bounds[i];
            const float height = i == CODUA_MODELS ? 300 : box.height;
            if (i == CODUA_MODELS) {
                SendMessageW(controls_[i], CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), pixel(box.height) - 4);
                SendMessageW(controls_[i], CB_SETITEMHEIGHT, 0, pixel(26));
            } else if (i == CODUA_EDITOR || i == CODUA_SEARCH || i == CODUA_RENAME) {
                const int pad = pixel(i == CODUA_SEARCH ? 3.0f : 8.0f);
                const int right = i == CODUA_EDITOR ? pixel(XUI_SCROLLBAR_GUTTER + 4) : pad;
                SendMessageW(controls_[i], EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(pad, right));
            }
            MoveWindow(controls_[i], pixel(box.x), pixel(box.y), pixel(box.width), pixel(height), TRUE);
            if (i >= CODUA_START_PROJECT || i == CODUA_SEARCH || i == CODUA_ARCHIVE) {
                ShowWindow(controls_[i], box.width > 0 ? SW_SHOWNA : SW_HIDE);
            }
        }
        editor_scrollbar_.layout();
    }

    static std::wstring control_text(HWND control)
    {
        const int length = GetWindowTextLengthW(control);
        std::wstring value(length + 1, L'\0');
        value.resize(GetWindowTextW(control, value.data(), length + 1));
        return value;
    }

    void replace_history(const codua_chat_catalog& catalog)
    {
        auto* updated = codua_chat_history_create(&catalog);
        verify(updated != nullptr, "Could not allocate Codua history");
        history_.reset(updated);
    }

    void refresh_history_tree()
    {
        struct Search {
            std::wstring query;
            std::exception_ptr error;
        } search{controls_[CODUA_SEARCH] ? control_text(controls_[CODUA_SEARCH]) : std::wstring{}, {}};
        const codua_chat_history_match_fn match = [](void* context, const char* label) noexcept {
            auto& state = *static_cast<Search*>(context);
            if (state.error) return false;
            try {
                const auto wide = wide_text(label);
                return FindStringOrdinal(FIND_FROMSTART, wide.c_str(), static_cast<int>(wide.size()),
                    state.query.c_str(), static_cast<int>(state.query.size()), TRUE) >= 0;
            } catch (...) {
                state.error = std::current_exception();
                return false;
            }
        };
        const auto state = codua_chat_get_state(session_.get());
        const bool updated = codua_chat_history_show(history_.get(), ui_.native_handle(), chat_.history, archive_view_,
            state.current_id, search.query.empty() ? nullptr : match, &search);
        if (search.error) std::rethrow_exception(search.error);
        verify(updated, "Could not refresh Codua history");
        if (window_) InvalidateRect(window_, nullptr, FALSE);
    }

    void apply_chat_theme(codua_chat_theme theme)
    {
        const auto& colors = *codua_chat_colors(theme);
        const HBRUSH brush = CreateSolidBrush(native_color(colors.field));
        verify(brush != nullptr, "Could not create the chat field brush");
        const HBRUSH search_brush = CreateSolidBrush(native_color(colors.sidebar));
        if (!search_brush || !codua_chat_apply_theme(&chat_, ui_.native_handle(), theme)) {
            DeleteObject(brush);
            if (search_brush) DeleteObject(search_brush);
            throw std::runtime_error("Could not apply the chat theme");
        }
        if (field_brush_) DeleteObject(field_brush_);
        if (search_brush_) DeleteObject(search_brush_);
        field_brush_ = brush;
        search_brush_ = search_brush;
        theme_ = theme;
        const auto caption = native_color(colors.background);
        const auto caption_text = native_color(colors.theme.tree.text);
        const auto border = native_color(colors.outline);
        DwmSetWindowAttribute(window_, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
        DwmSetWindowAttribute(window_, DWMWA_TEXT_COLOR, &caption_text, sizeof(caption_text));
        DwmSetWindowAttribute(window_, DWMWA_BORDER_COLOR, &border, sizeof(border));
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    void verify_chat_theme(codua_chat_theme theme)
    {
        const auto& colors = *codua_chat_colors(theme);
        const auto frame = capture();
        const auto matches = [&frame](xui::Point point, xui_color expected) {
            return frame.rgb_at(point) == rgb({expected.r, expected.g, expected.b});
        };
        verify(matches({280, 18}, colors.title) && matches({4, 84}, colors.sidebar) &&
            matches({322, CODUA_TRANSCRIPT_TOP + 2.0f}, colors.background),
            "xui background and transcript must use the selected theme");
        const auto check_field = [&](HWND edit, xui_color expected) {
            const HDC dc = GetDC(edit);
            verify(dc != nullptr, "Could not inspect the edit colors");
            const auto brush = reinterpret_cast<HBRUSH>(SendMessageW(window_, WM_CTLCOLOREDIT,
                reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(edit)));
            const auto text = GetTextColor(dc);
            const auto fill = GetBkColor(dc);
            ReleaseDC(edit, dc);
            LOGBRUSH info{};
            verify(GetObjectW(brush, sizeof(info), &info) && info.lbColor == native_color(expected) &&
                fill == native_color(expected) && text == native_color(colors.theme.tree.text),
                "Native edit must use the selected theme");
        };
        check_field(controls_[CODUA_EDITOR], colors.field);
        check_field(controls_[CODUA_SEARCH], colors.sidebar);
    }

    void verify_model_list_placement()
    {
        const HWND combo = controls_[CODUA_MODELS];
        COMBOBOXINFO info{};
        info.cbSize = sizeof(info);
        verify(GetComboBoxInfo(combo, &info), "Could not find the model list");
        SendMessageW(combo, CB_SHOWDROPDOWN, TRUE, 0);
        RECT client{}, field{}, popup{};
        const bool opened = SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0) &&
            GetClientRect(window_, &client) && GetWindowRect(combo, &field) && GetWindowRect(info.hwndList, &popup);
        const auto region = CreateRectRgn(0, 0, 0, 0);
        const bool rounded = region && GetWindowRgn(info.hwndList, region) == COMPLEXREGION &&
            !PtInRegion(region, 0, 0) && PtInRegion(region, (popup.right - popup.left) / 2, 0);
        if (region) DeleteObject(region);
        if (opened && rounded) verify_model_list_outline(info.hwndList, popup);
        MapWindowPoints(window_, nullptr, reinterpret_cast<POINT*>(&client), 2);
        SendMessageW(combo, CB_SHOWDROPDOWN, FALSE, 0);
        verify(rounded, "The classic model list must clip its outer corners");
        verify(opened && popup.bottom == field.top && popup.top >= client.top && popup.bottom <= client.bottom,
            "The bottom model selector must open above the field within the chat window");
        SendMessageW(combo, CB_SHOWDROPDOWN, TRUE, 0);
        RECT reopened{};
        const bool stable = GetWindowRect(info.hwndList, &reopened) && EqualRect(&popup, &reopened);
        SendMessageW(combo, CB_SHOWDROPDOWN, FALSE, 0);
        verify(stable, "Reopening the model list must keep the same bounds");

        const UINT dpi = GetDpiForWindow(combo);
        const int width = MulDiv(90, dpi, 96), height = MulDiv(26, dpi, 96);
        const HDC screen = GetDC(combo);
        verify(screen != nullptr, "Could not inspect the model row");
        const HDC dc = CreateCompatibleDC(screen);
        const HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
        ReleaseDC(combo, screen);
        verify(dc && bitmap, "Could not create the model row drawing surface");
        const auto previous = SelectObject(dc, bitmap);
        DRAWITEMSTRUCT row{};
        row.CtlType = ODT_COMBOBOX;
        row.itemID = static_cast<UINT>(-1);
        row.itemState = ODS_SELECTED;
        row.hwndItem = combo;
        row.hDC = dc;
        row.rcItem = {0, 0, width, height};
        const bool painted = SendMessageW(window_, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&row)) == TRUE;
        const auto corner = GetPixel(dc, MulDiv(3, dpi, 96), MulDiv(2, dpi, 96));
        const auto center = GetPixel(dc, width / 2, height / 2);
        row.CtlType = ODT_BUTTON;
        row.itemState = ODS_SELECTED | ODS_FOCUS;
        row.hwndItem = controls_[CODUA_CLASSIC_TAB];
        const bool tab_painted = SendMessageW(window_, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&row)) == TRUE;
        const auto tab_corner = GetPixel(dc, 0, 0);
        row.hwndItem = controls_[CODUA_ARCHIVE];
        const bool history_painted = SendMessageW(window_, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&row)) == TRUE;
        const auto history_corner = GetPixel(dc, 0, 0);
        const auto history_fill = GetPixel(dc, width - MulDiv(10, dpi, 96), height / 2);
        row.hwndItem = controls_[CODUA_ACTIONS];
        row.itemState = 0;
        const bool actions_painted = SendMessageW(window_, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&row)) == TRUE;
        const auto& colors = *codua_chat_colors(theme_);
        const int step = MulDiv(5, dpi, 96);
        const int dot_size = MulDiv(2, dpi, 96);
        bool has_dots = true;
        for (int i = -1; i <= 1; ++i) {
            has_dots &= GetPixel(dc, width / 2, height / 2 + i * step) == native_color(colors.heading);
        }
        has_dots &= GetPixel(dc, width / 2, height / 2 + step / 2) == native_color(colors.field);
        has_dots &= GetPixel(dc, width / 2 + dot_size - dot_size / 2, height / 2) == native_color(colors.field);
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteDC(dc);
        verify(painted && corner == native_color(colors.field) && center == native_color(colors.theme.tree.selected),
            "The selected model must have a rounded highlight");
        verify(tab_painted && tab_corner == native_color(colors.field),
            "The pressed and focused tab must keep its corners clear");
        verify(history_painted && history_corner == native_color(colors.sidebar) &&
            history_fill == native_color(colors.theme.tree.selected),
            "The history toggle must use a rounded highlight");
        verify(actions_painted && has_dots && control_text(controls_[CODUA_ACTIONS]) == L"会话操作",
            "The conversation actions button must show three dots and retain its label");
    }

    void verify_model_list_outline(HWND list, const RECT& popup)
    {
        RECT list_client{}, last_row{};
        const auto last_item = SendMessageW(list, LB_GETCOUNT, 0, 0) - 1;
        verify(last_item >= 0 && GetClientRect(list, &list_client) &&
            SendMessageW(list, LB_GETITEMRECT, last_item, reinterpret_cast<LPARAM>(&last_row)) != LB_ERR &&
            last_row.bottom <= list_client.bottom, "The frame must leave room for the model rows");
        verify_popup_outline(list, popup);
    }

    void verify_popup_outline(HWND popup, const RECT& bounds)
    {
        const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
        const HDC screen = GetDC(popup);
        verify(screen != nullptr, "Could not inspect the popup outline");
        const HDC dc = CreateCompatibleDC(screen);
        const HBITMAP bitmap = CreateCompatibleBitmap(screen, width, height);
        ReleaseDC(popup, screen);
        verify(dc && bitmap, "Could not create the popup drawing surface");
        const auto previous = SelectObject(dc, bitmap);
        SendMessageW(popup, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_NONCLIENT | PRF_CLIENT | PRF_ERASEBKGND);
        const auto outline = native_color(codua_chat_colors(theme_)->outline);
        const int corner = MulDiv(6, GetDpiForWindow(popup), 96);
        bool continuous = true;
        for (int x = corner; x < width - corner; ++x) {
            continuous &= GetPixel(dc, x, 0) == outline && GetPixel(dc, x, height - 1) == outline;
        }
        for (int y = corner; y < height - corner; ++y) {
            continuous &= GetPixel(dc, 0, y) == outline && GetPixel(dc, width - 1, y) == outline;
        }
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteDC(dc);
        verify(continuous, "The popup outline must stay continuous on all four edges");
    }

    void choose_chat_theme()
    {
        RECT bounds{};
        GetWindowRect(controls_[CODUA_CLASSIC_MENU], &bounds);
        const UINT chosen = show_chat_menu({bounds.left, bounds.bottom}, {L"深色", L"浅色", L"经典浅色"},
            TPM_LEFTALIGN, static_cast<UINT>(theme_) + 1);
        if (!chosen) return;
        const auto theme = static_cast<codua_chat_theme>(chosen - 1);
        if (theme != theme_) apply_chat_theme(theme);
        const DWORD saved = theme;
        RegSetKeyValueW(HKEY_CURRENT_USER, settings_key, theme_value, REG_DWORD, &saved, sizeof(saved));
    }

    void history_actions()
    {
        const auto state = codua_chat_get_state(session_.get());
        const unsigned flags = codua_chat_history_flags(history_.get(), state.current_id);
        if (*state.pending_id || !flags) return;
        RECT bounds{};
        GetWindowRect(controls_[CODUA_ACTIONS], &bounds);
        const auto chosen = show_chat_menu({bounds.right, bounds.bottom}, {
            flags & CODUA_HISTORY_PINNED ? L"取消置顶" : L"置顶",
            flags & CODUA_HISTORY_ARCHIVED ? L"移回历史" : L"归档",
            L"重命名"}, TPM_RIGHTALIGN);
        if (chosen == 3) show_rename(true);
        else if (chosen) chat_request(chosen == 1 ? CODUA_CHAT_PIN : CODUA_CHAT_ARCHIVE);
    }

    void show_rename(bool editing)
    {
        ShowWindow(controls_[CODUA_ACTIONS], editing ? SW_HIDE : SW_SHOWNA);
        for (const auto control : {controls_[CODUA_RENAME], controls_[CODUA_RENAME_SAVE], controls_[CODUA_RENAME_CANCEL]}) {
            ShowWindow(control, editing ? SW_SHOWNA : SW_HIDE);
        }
        if (editing) {
            SetWindowTextW(controls_[CODUA_RENAME], wide_text(codua_chat_get_state(session_.get()).title).c_str());
            SendMessageW(controls_[CODUA_RENAME], EM_SETSEL, 0, -1);
            SetFocus(controls_[CODUA_RENAME]);
        }
    }

    void save_rename()
    {
        chat_request(CODUA_CHAT_RENAME, utf8_text(control_text(controls_[CODUA_RENAME])).c_str());
    }

    void stop_prompt()
    {
        const auto result = codua_chat_stop(session_.get());
        verify(result != CODUA_CHAT_FAILED, "Could not request cancellation");
        if (result == CODUA_CHAT_CHANGED) sync_chat_controls();
    }

    void send_prompt()
    {
        chat_request(CODUA_CHAT_SEND, utf8_text(control_text(controls_[CODUA_EDITOR])).c_str());
    }

    unsigned selected_profile() const
    {
        return static_cast<unsigned>(SendMessageW(controls_[CODUA_MODELS], CB_GETCURSEL, 0, 0) + 1);
    }

    void sync_chat_controls()
    {
        const auto state = codua_chat_get_state(session_.get());
        const wchar_t* icon = state.send == CODUA_CHAT_SEND_STOP || state.send == CODUA_CHAT_SEND_STOPPING ? L"■" : L"⬆";
        SetWindowTextW(controls_[CODUA_SEND], icon);
        verify(xui_set_text(ui_.native_handle(), chat_.readiness,
            state.send == CODUA_CHAT_SEND_READY ? "ready" : "busy"), "Could not update chat status");
        EnableWindow(controls_[CODUA_SEND], state.send == CODUA_CHAT_SEND_READY || state.send == CODUA_CHAT_SEND_STOP);
        EnableWindow(controls_[CODUA_EDITOR], state.editor_enabled);
        EnableWindow(controls_[CODUA_MODELS], state.models_enabled);
        EnableWindow(controls_[CODUA_ACTIONS], !*state.pending_id &&
            codua_chat_history_flags(history_.get(), state.current_id) != 0);
        if (welcome_visible_ != show_welcome()) layout_composer();
        InvalidateRect(window_, nullptr, FALSE);
    }

    bool show_welcome() const
    {
        const auto state = codua_chat_get_state(session_.get());
        return !state.has_transcript && !*state.pending_id && state.send == CODUA_CHAT_SEND_READY &&
            std::string_view(state.current_id) == "new";
    }

    void insert_starter(int id)
    {
        const wchar_t* const prompts[] = {
            L"请介绍当前项目的结构、主要模块和运行方式。",
            L"我想实现一个新功能。请先查看现有实现，再和我一起明确需求。",
            L"请根据下面的现象和日志，帮我定位问题：",
        };
        const HWND editor = controls_[CODUA_EDITOR];
        const int length = GetWindowTextLengthW(editor);
        const auto prompt = std::wstring(length ? L"\r\n\r\n" : L"") + prompts[id - CODUA_START_PROJECT];
        SetFocus(editor);
        SendMessageW(editor, EM_SETSEL, length, length);
        SendMessageW(editor, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(prompt.c_str()));
    }

    void chat_request(codua_chat_action action, const char* value = nullptr)
    {
        const auto result = codua_chat_request(session_.get(), action, value, selected_profile());
        verify(result != CODUA_CHAT_FAILED, "Could not request the conversation");
        if (result == CODUA_CHAT_CHANGED) {
            show_rename(false);
            sync_chat_controls();
        }
    }

    bool write_history_request(const char* id, const char* action, unsigned profile, const char* text)
    {
        const std::unique_ptr<char, decltype(&std::free)> bytes(
            codua_chat_encode_request(id, action, profile, text), std::free);
        if (!bytes) return false;
        DeleteFileW(history_cancel_path_.c_str());
        std::ofstream request(history_selection_path_, std::ios::binary);
        request << bytes.get();
        request.close();
        return static_cast<bool>(request);
    }

    bool receive_history_preview(bool streaming)
    {
        const auto& path = streaming ? history_stream_path_ : history_preview_path_;
        std::ifstream file(path, std::ios::binary);
        if (!file) return false;
        std::string bytes{std::istreambuf_iterator<char>(file), {}};
        file.close();
        if (streaming && bytes == last_stream_) return false;
        ChatPacket decoded;
        const auto state = codua_chat_get_state(session_.get());
        const auto result = codua_chat_decode_preview(bytes.data(), bytes.size(), state.pending_id, &decoded.value);
        verify(result != CODUA_CHAT_PACKET_NO_MEMORY, "Could not allocate the Codua preview");
        if (result != CODUA_CHAT_PACKET_OK) return false;
        const auto& reply = decoded.value.reply;
        if (streaming != (reply.kind == CODUA_CHAT_STREAM) ||
            !codua_chat_accepts(session_.get(), reply.token, reply.kind)) return false;
        if (!streaming) {
            if (!DeleteFileW(path.c_str())) return false;
            DeleteFileW(history_stream_path_.c_str());
            last_stream_.clear();
            if (decoded.value.has_catalog) replace_history(decoded.value.catalog);
        }
        const std::string_view current = state.current_id;
        const bool save_editor = reply.kind == CODUA_CHAT_IDLE && !current.empty() &&
            current != "new" && current != reply.resolved_id;
        const auto editor = save_editor ? utf8_text(control_text(controls_[CODUA_EDITOR])) : std::string{};
        const char* editor_update = nullptr;
        verify(codua_chat_receive(session_.get(), &reply, editor.c_str(),
            streaming ? 0 : selected_profile(), &editor_update) == CODUA_CHAT_CHANGED,
            "Could not apply the conversation update");
        if (editor_update) SetWindowTextW(controls_[CODUA_EDITOR], wide_text(editor_update).c_str());

        if (streaming) {
            last_stream_ = std::move(bytes);
            InvalidateRect(window_, nullptr, FALSE);
            if (chat_test_ && !test_stream_seen_ && last_stream_.find("模拟流式片段") != std::string::npos) {
                verify(test_editor_shortcut(XUI_MOD_CONTROL), "Ctrl+Enter must be consumed while generating");
                verify(codua_chat_get_state(session_.get()).send == CODUA_CHAT_SEND_STOP &&
                    !std::filesystem::exists(history_cancel_path_), "Ctrl+Enter must not stop generation");
                SendMessageW(controls_[CODUA_SEND], BM_CLICK, 0, 0);
                verify(codua_chat_get_state(session_.get()).send == CODUA_CHAT_SEND_STOPPING,
                    "The Stop button must still stop generation");
                test_stream_seen_ = true;
            }
            return true;
        }
        sync_chat_controls();
        if (*codua_chat_get_state(session_.get()).pending_id) {
            show_rename(false);
            return true;
        }
        refresh_history_tree();
        if (state.send == CODUA_CHAT_SEND_DISABLED && std::string_view(reply.token) == "new" &&
            GetFocus() == window_) {
            SetFocus(controls_[CODUA_EDITOR]);
        }
        if (self_test_) {
            verify_history_preview(reply);
        }
        return true;
    }

    void verify_transcript_copy(const codua_chat_reply& reply)
    {
        constexpr std::string_view fixture_text = "之前的会话内容";
        size_t row = 0;
        while (row < reply.row_count && std::string_view(reply.rows[row].label).substr(0, fixture_text.size()) != fixture_text) {
            ++row;
        }
        verify(row < reply.row_count, "The copy test needs the fixture transcript");
        RECT client{};
        verify(GetClientRect(window_, &client), "Read transcript test viewport");
        const float scale = window_dpi() / 96.0f;
        const auto bounds = codua_chat_transcript_content_bounds(client.right / scale, client.bottom / scale, sidebar_visible_);
        const auto style = xui_get_theme(ui_.native_handle()).tree;
        const auto layout = xui_d3d11_wrapped_text_layout(renderer_.get());
        const auto& geometry = layout.geometry;
        const float width = bounds.width - 36;
        const auto row_height = [&](const char* text) {
            return std::max(style.row_height, layout.height(geometry.context, text, style.text_size, width));
        };
        float top = bounds.y;
        for (size_t i = 0; i < row; ++i) top += row_height(reply.rows[i].label);
        verify(std::string_view(reply.rows[row].id).substr(0, 2) == "u:",
            "The Lua transcript must identify the user message as a bubble");
        const auto mark = [](void* context, xui_rect rect) { *static_cast<xui_rect*>(context) = rect; };
        xui_rect first{}, last{};
        const char* text = reply.rows[row].label;
        const float cap = std::min(640.0f, (bounds.width - XUI_SCROLLBAR_GUTTER - 16) * 0.74f) - 32;
        const float text_width = std::min(cap, std::max(12.0f, layout.width(geometry.context, text, style.text_size)));
        const xui_rect text_bounds{bounds.x + bounds.width - XUI_SCROLLBAR_GUTTER - 24 - text_width, top + 12,
            text_width, layout.height(geometry.context, text, style.text_size, text_width)};
        const auto frame = capture();
        const auto color = codua_chat_colors(theme_)->user_bubble;
        verify(text_bounds.x > bounds.x + bounds.width / 2 || std::strlen(text) > fixture_text.size(),
            "Short user messages must appear on the right");
        verify(frame.rgb_at({text_bounds.x - 8, text_bounds.y + text_bounds.height / 2}) ==
            rgb({color.r, color.g, color.b}), "The user message must show its bubble color");
        verify(geometry.range(geometry.context, text, style.text_size, text_bounds, 9, 12, mark, &first) &&
            geometry.range(geometry.context, text, style.text_size, text_bounds, 12, 15, mark, &last),
            "Could not locate the Chinese copy test characters");
        std::string expected = "会话";
        if (const auto newline = std::strchr(text, '\n')) {
            const auto offset = static_cast<size_t>(newline + 1 - text);
            verify(std::string_view(newline + 1).substr(0, 6) == "第二" &&
                geometry.range(geometry.context, text, style.text_size, text_bounds, offset + 3, offset + 6, mark, &last),
                "Could not locate the second line in the user bubble");
            expected.assign(text + 9, offset + 6 - 9);
        }
        send_pointer(WM_LBUTTONDOWN, {first.x + first.width / 4, first.y + first.height / 2});
        const xui::Point end{last.x + last.width * 0.75f, last.y + last.height / 2};
        send_pointer(WM_MOUSEMOVE, end);
        send_pointer(WM_LBUTTONUP, end);
        xui_input_event copy{};
        copy.type = XUI_INPUT_KEY_DOWN;
        copy.modifiers = XUI_MOD_CONTROL;
        copy.data.key.code = XUI_KEY_C;
        verify((dispatch_window_input(copy) & XUI_INPUT_HANDLED) && test_copied_text_ == expected,
            "The copy shortcut did not return the selected transcript text");
    }

    bool test_editor_shortcut(unsigned modifiers, WPARAM key = VK_RETURN, LPARAM flags = 0)
    {
        BYTE original[256]{}, keys[256]{};
        verify(GetKeyboardState(original), "Could not read the test keyboard state");
        if (modifiers & XUI_MOD_CONTROL) keys[VK_CONTROL] = 0x80;
        if (modifiers & XUI_MOD_SHIFT) keys[VK_SHIFT] = 0x80;
        verify(SetKeyboardState(keys), "Could not set the test keyboard state");
        const MSG message{controls_[CODUA_EDITOR], WM_KEYDOWN, key, flags, 0, {}};
        const bool handled = dispatch_chat_shortcut(message);
        verify(SetKeyboardState(original), "Could not restore the test keyboard state");
        return handled;
    }

    void verify_history_preview(const codua_chat_reply& reply)
    {
        if (chat_test_) {
            const auto kind = reply.kind;
            const std::string_view status(reply.status);
            const auto state = codua_chat_get_state(session_.get());
            if (test_chat_stage_ == 0) {
                ++test_chat_stage_;
                apply_chat_theme(CODUA_THEME_CLASSIC);
                verify(!welcome_visible_, "The classic layout must display existing conversations");
                verify_transcript_copy(reply);
                verify(SendMessageW(controls_[CODUA_MODELS], CB_SETCURSEL, 1, 0) == 1, "Could not select the second model");
                const HWND editor = controls_[CODUA_EDITOR];
                SetWindowTextW(editor, L"");
                verify(!test_editor_shortcut(0), "Plain Enter must pass through to the editor");
                SendMessageW(editor, WM_CHAR, L'\r', 0);
                verify(control_text(editor) == L"\r\n", "Plain Enter must insert a newline");
                SetWindowTextW(editor, L"继续聊天测试");
                verify(!test_editor_shortcut(XUI_MOD_CONTROL | XUI_MOD_SHIFT), "Shortcut modifiers must match exactly");
                SendMessageW(editor, WM_IME_STARTCOMPOSITION, 0, 0);
                verify(!test_editor_shortcut(XUI_MOD_CONTROL), "Ctrl+Enter must reach the IME during composition");
                SendMessageW(editor, WM_IME_ENDCOMPOSITION, 0, 0);
                verify(!test_editor_shortcut(XUI_MOD_CONTROL, VK_PROCESSKEY), "IME-owned keys must pass through");
                verify(test_editor_shortcut(XUI_MOD_CONTROL, VK_RETURN, 1L << 30) &&
                    codua_chat_get_state(session_.get()).send == CODUA_CHAT_SEND_READY,
                    "Holding Enter must not send a message");
                verify(test_editor_shortcut(XUI_MOD_CONTROL), "Ctrl+Enter was not recognized");
                verify(codua_chat_get_state(session_.get()).send == CODUA_CHAT_SEND_STOP, "Composer did not submit the message");
                return;
            }
            if (test_chat_stage_ == 6) {
                ++test_chat_stage_;
                verify(std::string_view(state.current_id) == "new", "Could not create a blank conversation");
                SendMessageW(window_, WM_COMMAND, MAKEWPARAM(0, BN_CLICKED), reinterpret_cast<LPARAM>(controls_[CODUA_ARCHIVE]));
                SetWindowTextW(controls_[CODUA_SEARCH], L"");
                SetWindowTextW(controls_[CODUA_EDITOR], L"新增会话测试");
                SendMessageW(controls_[CODUA_SEND], BM_CLICK, 0, 0);
                verify(codua_chat_get_state(session_.get()).send == CODUA_CHAT_SEND_STOP,
                    "Clicking Send must submit the message");
                return;
            }
            const unsigned flags = codua_chat_history_flags(history_.get(), state.current_id);
            if (test_chat_stage_ == 1) {
                ++test_chat_stage_;
                verify(test_stream_seen_ && kind == CODUA_CHAT_SENT && status.find("已停止") != std::string_view::npos,
                    "The streamed turn did not stop and finish correctly");
                verify(control_text(controls_[CODUA_EDITOR]).empty(), "The streamed turn did not clear the composer");
                apply_chat_theme(CODUA_THEME_DARK);
                show_rename(true);
                SetWindowTextW(controls_[CODUA_RENAME], L"重命名后的离线会话");
                SendMessageW(window_, WM_COMMAND, MAKEWPARAM(0, BN_CLICKED), reinterpret_cast<LPARAM>(controls_[CODUA_RENAME_SAVE]));
                return;
            }
            if (test_chat_stage_ == 2) {
                ++test_chat_stage_;
                verify(std::string_view(state.title) == "重命名后的离线会话", "Rename did not update the title");
                chat_request(CODUA_CHAT_PIN);
                return;
            }
            if (test_chat_stage_ == 3) {
                ++test_chat_stage_;
                verify(flags & CODUA_HISTORY_PINNED, "Pin did not refresh the history catalog");
                chat_request(CODUA_CHAT_ARCHIVE);
                return;
            }
            if (test_chat_stage_ == 4) {
                ++test_chat_stage_;
                verify(flags & CODUA_HISTORY_ARCHIVED, "Archive did not refresh the history catalog");
                click({120, CODUA_HISTORY_TOP + 36});
                verify(!*codua_chat_get_state(session_.get()).pending_id, "Archived conversation remained in the history view");
                SendMessageW(window_, WM_COMMAND, MAKEWPARAM(0, BN_CLICKED), reinterpret_cast<LPARAM>(controls_[CODUA_ARCHIVE]));
                SetWindowTextW(controls_[CODUA_SEARCH], L"missing");
                click({120, CODUA_HISTORY_TOP + 36});
                verify(!*codua_chat_get_state(session_.get()).pending_id, "An unmatched search still had an interactive row");
                SetWindowTextW(controls_[CODUA_SEARCH], L"离线");
                click({120, CODUA_HISTORY_TOP + 36});
                verify(*codua_chat_get_state(session_.get()).pending_id, "Archived matching conversation could not be opened");
                return;
            }
            if (test_chat_stage_ == 5) {
                ++test_chat_stage_;
                chat_request(CODUA_CHAT_OPEN, "new");
                return;
            }
            verify(kind == CODUA_CHAT_SENT && std::string_view(state.current_id) != "new" &&
                (flags & CODUA_HISTORY_SESSION) && !(flags & CODUA_HISTORY_ARCHIVED) &&
                codua_chat_history_session_count(history_.get()) == 2,
                "The new conversation did not enter the live history catalog");
        } else {
            const auto pixels = capture();
            unsigned text_pixels = 0;
            for (float y = CODUA_TRANSCRIPT_TOP + 24; y < CODUA_TRANSCRIPT_TOP + 48; ++y) {
                for (float x = CODUA_CONVERSATION_X + 24; x < CODUA_CONVERSATION_X + 260; ++x) {
                    text_pixels += (pixels.rgb_at({x, y}) & 0x00FF0000) >= 0x00900000;
                }
            }
            verify(text_pixels > 20, "Conversation text was not rendered");
        }
        std::puts("XUI_PREVIEW_READY");
        std::fflush(stdout);
        PostMessageW(window_, WM_CLOSE, 0, 0);
    }

    void send_wheel(xui::Point position, int delta)
    {
        const float scale = window_dpi() / 96.0f;
        POINT point{std::lround(position.x * scale), std::lround(position.y * scale)};
        verify(ClientToScreen(window_, &point), "Convert wheel coordinates");
        SendMessageW(window_, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<short>(delta)),
            MAKELPARAM(point.x, point.y));
        verify(!window_failed_, "Wheel message failed");
    }

    void run_tree_self_test()
    {
        constexpr xui::Point planning_disclosure{364, 108};
        constexpr xui::Point third_row{440, 132};
        constexpr xui::Point selected_pixel{612, 126};
        constexpr xui::Point top_row{440, 84};
        constexpr xui::Point bottom_row{440, 252};

        click(third_row);
        verify(selected_node_ == "debug" && selections_ == 1, "A collapsed branch exposed its children");

        send_pointer(WM_LBUTTONDOWN, planning_disclosure);
        send_pointer(WM_LBUTTONUP, {400, planning_disclosure.y});
        verify(selected_node_ == "debug" && selections_ == 1, "A drag from disclosure selected a node");
        click(planning_disclosure);
        verify(selections_ == 1, "Expanding a node emitted a selection");
        click(third_row);
        verify(selected_node_ == "requirements" && selections_ == 2, "Expanded node did not select its child");
        verify(capture().rgb_at(selected_pixel) == rgb(tree_style.selected), "Selection highlight was not rendered");

        click(planning_disclosure);
        verify(selections_ == 2 && capture().rgb_at(selected_pixel) == rgb(tree_style.background),
            "Collapsing a branch left its child's highlight visible");

        send_wheel({312, 108}, -WHEEL_DELTA * 20);
        click(top_row);
        verify(selected_node_ == "work", "Wheel outside the tree scrolled it");
        send_wheel(top_row, -WHEEL_DELTA * 20);
        click(bottom_row);
        verify(selected_node_ == "personal", "Wheel did not reach the last visible root");

        click({348, bottom_row.y});
        send_wheel(bottom_row, -WHEEL_DELTA * 20);
        click(bottom_row);
        verify(selected_node_ == "reading", "Wheel did not reach the last expanded child");
        click({348, 204});
        click(bottom_row);
        verify(selected_node_ == "personal", "Collapsing a scrolled branch did not clamp the scroll position");
        send_wheel(top_row, WHEEL_DELTA * 20);
        click(top_row);
        verify(selected_node_ == "work", "Wheel did not return to the first row");

        const int selections_before_scroll = selections_;
        send_pointer(WM_LBUTTONDOWN, {626, 90});
        verify(GetCapture() == window_, "Scrollbar did not capture the pointer");
        send_pointer(WM_MOUSEMOVE, {680, 320});
        send_pointer(WM_LBUTTONUP, {680, 320});
        verify(selections_ == selections_before_scroll, "Dragging the scrollbar selected a row");
        click(bottom_row);
        verify(selected_node_ == "personal", "Dragging outside did not scroll to the last row");
        send_pointer(WM_LBUTTONDOWN, {626, 252});
        send_pointer(WM_MOUSEMOVE, {680, 36});
        send_pointer(WM_LBUTTONUP, {680, 36});
        click(top_row);
        verify(selected_node_ == "work", "Dragging outside did not return to the first row");

        const auto holder = ui_.add_panel(xui::Ui::root, {102, 264, 148, 24}, background);
        ui_.add_tree(holder, {0, 0, 148, 72}, {{"first", "可见", {}}, {"clipped", "裁剪", {}}},
            [this](std::string_view id, std::string_view) { selected_node_ = id; }, tree_style);
        send_wheel({160, 296}, -WHEEL_DELTA);
        click({160, 296});
        verify(selected_node_ == "work" && capture().rgb_at({108, 296}) == rgb(background),
            "A tree row escaped its parent clip");
        click({160, 276});
        verify(selected_node_ == "first", "The visible portion of a clipped tree was not interactive");
        send_wheel({160, 276}, -WHEEL_DELTA);
        click({160, 276});
        verify(selected_node_ == "clipped", "The clipped viewport could not scroll to its last node");
    }

    void run_capture_self_test()
    {
        ui_.add_button(xui::Ui::root, {218, 230, 86, 35}, "另一个", [this] { ++selections_; }, button_style);
        constexpr xui::Point first{48, 136}, second{240, 244};
        const int first_clicks = clicks_, second_clicks = selections_;
        send_pointer(WM_LBUTTONDOWN, first);
        verify(GetCapture() == window_, "Win32 did not capture the press");
        send_pointer(WM_MOUSEMOVE, second);
        send_pointer(WM_LBUTTONUP, second);
        verify(clicks_ == first_clicks && selections_ == second_clicks && GetCapture() != window_,
            "Releasing over another button activated a button or kept capture");
        send_pointer(WM_LBUTTONDOWN, first);
        SendMessageW(window_, WM_CANCELMODE, 0, 0);
        send_pointer(WM_LBUTTONUP, first);
        verify(clicks_ == first_clicks && GetCapture() != window_, "Cancelled press activated a button");
        click(second);
        verify(selections_ == second_clicks + 1, "The other button did not accept a new click");
    }

    void run_input_self_test()
    {
        click({440, 84});
        const int before = selections_;
        for (const WPARAM key : {VK_HOME, VK_RIGHT, VK_RIGHT, VK_RIGHT, VK_RETURN}) {
            SendMessageW(window_, WM_KEYDOWN, key, 0);
            SendMessageW(window_, WM_KEYUP, key, 0);
        }
        verify(selections_ == before + 1 && selected_node_ == "requirements",
            "Win32 keyboard events did not expand and select the tree row");
        SendMessageW(window_, WM_KEYDOWN, VK_RETURN, 1L << 30);
        verify(selections_ == before + 1, "Repeated Enter selected a tree row again");

        char committed[8]{};
        const auto ui = ui_.native_handle();
        verify(xui_set_input_handler(ui, counter_, [](void* context, const xui_input_event* event) noexcept {
            if (event->type != XUI_INPUT_TEXT) return false;
            auto* output = static_cast<char*>(context);
            const auto length = std::strlen(event->data.text);
            const auto used = std::strlen(output);
            if (length + used < 8) std::memcpy(output + used, event->data.text, length + 1);
            return true;
        }, committed) && xui_focus(ui, counter_), "Could not focus the UTF-8 input probe");
        SendMessageW(window_, WM_CHAR, 0x4f60, 0);
        SendMessageW(window_, WM_CHAR, 0xd83d, 0);
        SendMessageW(window_, WM_CHAR, 0xde00, 0);
        verify(std::strcmp(committed, "你😀") == 0, "Committed Win32 Unicode text was not delivered as UTF-8");
        xui_set_input_handler(ui, counter_, nullptr, nullptr);
        verify(!window_failed_, "A translated input message failed");
    }

    void bind_back_buffer(float dpi)
    {
        ComPtr<IDXGISurface> buffer;
        check(swap_chain_->GetBuffer(0, IID_PPV_ARGS(buffer.GetAddressOf())), "Get D3D11 back buffer");
        check(xui_d3d11_bind_target(renderer_.get(), buffer.Get(), dpi), "Bind Direct2D to the D3D11 back buffer");
    }

    bool draw()
    {
        RECT client{};
        GetClientRect(window_, &client);
        if (client.right <= 0 || client.bottom <= 0 || IsIconic(window_)) {
            return false;
        }
        const auto width = static_cast<UINT>(client.right);
        const auto height = static_cast<UINT>(client.bottom);
        const float dpi = window_dpi();
        if (width != width_ || height != height_ || dpi != dpi_) {
            xui_d3d11_unbind_target(renderer_.get());
            if (width != width_ || height != height_) {
                check(swap_chain_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0), "Resize swap chain");
            }
            bind_back_buffer(dpi);
            width_ = width;
            height_ = height;
            dpi_ = dpi;
            const float view_width = width * 96.0f / dpi;
            const float view_height = height * 96.0f / dpi;
            if (history_path_.empty()) ui_.resize(view_width, view_height);
            else layout_composer();
        }

        HRESULT result = xui_d3d11_draw(renderer_.get(), ui_.native_handle());
        if (result == D2DERR_RECREATE_TARGET) {
            xui_d3d11_unbind_target(renderer_.get());
            bind_back_buffer(dpi);
            result = xui_d3d11_draw(renderer_.get(), ui_.native_handle());
        }
        check(result, "Draw xui frame");
        return true;
    }

    Pixels capture()
    {
        verify(draw(), "Test window has an empty client area");
        ComPtr<ID3D11Texture2D> buffer;
        check(swap_chain_->GetBuffer(0, IID_PPV_ARGS(buffer.GetAddressOf())), "Get rendered texture");
        D3D11_TEXTURE2D_DESC desc{};
        buffer->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        desc.MiscFlags = 0;
        ComPtr<ID3D11Texture2D> staging;
        check(device_->CreateTexture2D(&desc, nullptr, staging.GetAddressOf()), "Create readback texture");
        Pixels pixels{desc.Width, desc.Height, dpi_ / 96.0f,
            std::vector<std::uint32_t>(static_cast<std::size_t>(desc.Width) * desc.Height)};
        d3d_context_->CopyResource(staging.Get(), buffer.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(d3d_context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped), "Read rendered pixels");
        const auto* data = static_cast<const unsigned char*>(mapped.pData);
        for (UINT row = 0; row < desc.Height; ++row) {
            std::memcpy(pixels.bgra.data() + static_cast<std::size_t>(row) * desc.Width,
                data + static_cast<std::size_t>(row) * mapped.RowPitch, desc.Width * sizeof(std::uint32_t));
        }
        d3d_context_->Unmap(staging.Get(), 0);
        return pixels;
    }

    bool self_test_;
    bool chat_test_;
    int test_chat_stage_ = 0;
    bool test_stream_seen_ = false;
    std::filesystem::path history_path_;
    std::filesystem::path history_stop_path_;
    std::filesystem::path history_selection_path_;
    std::filesystem::path history_preview_path_;
    std::filesystem::path history_stream_path_;
    std::filesystem::path history_cancel_path_;
    std::filesystem::path history_wrap_path_;
    std::unique_ptr<codua_chat_history, decltype(&codua_chat_history_destroy)> history_{
        nullptr, codua_chat_history_destroy};
    codua_chat_view chat_{};
    HWND controls_[CODUA_CONTROL_COUNT]{};
    HWND actions_tooltip_ = nullptr;
    codua_chat_theme theme_ = CODUA_THEME_DARK;
    ModelListContext model_list_{};
    bool welcome_visible_ = false;
    bool sidebar_visible_ = true;
    bool history_collapsed_ = false;
    bool classic_menu_ = false;
    bool theme_menu_open_ = false;
    bool test_theme_menu_ = false;
    bool theme_menu_verified_ = false;
    HWND theme_menu_window_ = nullptr;
    HWND ime_editor_ = nullptr;
    const xui_button_action send_action_{XUI_KEY_ENTER, XUI_MOD_CONTROL, [](void* context) noexcept {
        auto& app = *static_cast<Demo*>(context);
        try {
            app.send_prompt();
        } catch (...) { app.chat_error_ = std::current_exception(); }
    }, this};
    EditorScrollbar editor_scrollbar_;
    HBRUSH field_brush_ = nullptr;
    HBRUSH search_brush_ = nullptr;
    std::exception_ptr chat_error_;
    bool archive_view_ = false;
    std::string last_stream_;
    std::string test_copied_text_;
    xui_win32_input input_{};
    bool window_failed_ = false;
    HWND window_ = nullptr;
    UINT width_ = 0;
    UINT height_ = 0;
    float dpi_ = 0;
    int clicks_ = 0;
    int selections_ = 0;
    std::string selected_node_;
    xui::WidgetId counter_{};
    xui::WidgetId selection_{};
    xui::Ui ui_;
    std::unique_ptr<codua_chat_session, decltype(&codua_chat_session_destroy)> session_{
        nullptr, codua_chat_session_destroy};
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> d3d_context_;
    ComPtr<IDXGISwapChain1> swap_chain_;
    std::unique_ptr<xui_d3d11_renderer, decltype(&xui_d3d11_destroy)> renderer_{nullptr, xui_d3d11_destroy};
};

} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int count = 0;
    const std::unique_ptr<wchar_t*, decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(), &count), &LocalFree);
    const auto option = args && count >= 2 ? std::wstring_view(args.get()[1]) : std::wstring_view{};
    const bool self_test = option == L"--self-test";
    const bool chat_test = option == L"--history-chat-self-test";
    const bool history_test = option == L"--history-self-test" || chat_test;
    const bool history = option == L"--history" || history_test;
    try {
        verify(args && (history ? count == 3 && *args.get()[2] : count == (self_test ? 2 : 1)),
            "Invalid xui command line");
        Demo app(self_test || history_test, history ? std::filesystem::path(args.get()[2]) : std::filesystem::path{},
            chat_test);
        app.initialize(instance);
        if (self_test) {
            app.run_self_test();
            std::puts("xui Win32 rendering and input checks passed");
            return 0;
        }
        if (history_test) {
            return app.run_history_self_test();
        }
        return app.run(history ? SW_SHOWNORMAL : show);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        if (!self_test && !history) {
            MessageBoxA(nullptr, error.what(), "xui", MB_OK | MB_ICONERROR);
        }
        return 1;
    }
}
