#include "d3d11_renderer.h"
#include "chat_history.h"
#include "folder_icon.h"
#include "ui.hpp"
#include "win32_controls.h"
#include "win32_input.h"

#include <commctrl.h>
#include <commdlg.h>
#include <d2d1.h>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <winhttp.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <cmath>
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <type_traits>

namespace {

using Microsoft::WRL::ComPtr;

constexpr wchar_t window_class[] = L"xui.demo";
constexpr wchar_t settings_key[] = L"Software\\Codua\\xui";
constexpr wchar_t theme_value[] = L"Theme";
constexpr int popup_radius = 6;
constexpr UINT focus_composer_message = WM_APP + 1;
constexpr UINT pick_workspace_message = WM_APP + 2;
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

std::string load_chat_layout()
{
    wchar_t executable[32768];
    const DWORD length = GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
    verify(length && length < std::size(executable), "Could not locate chat.layout.json");
    const auto path = std::filesystem::path(executable).parent_path() / L"chat.layout.json";
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    verify(size > 0 && size <= XUI_LAYOUT_MAX_BYTES, "Missing or invalid chat.layout.json beside xui_demo.exe");
    std::string data(static_cast<std::size_t>(size), '\0');
    verify(static_cast<bool>(file.seekg(0).read(data.data(), static_cast<std::streamsize>(data.size()))),
        "Could not read chat.layout.json");
    return data;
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

codua_chat_theme load_chat_theme()
{
    DWORD theme = CODUA_THEME_DARK;
    DWORD size = sizeof(theme);
    if (RegGetValueW(HKEY_CURRENT_USER, settings_key, theme_value, RRF_RT_REG_DWORD, nullptr, &theme, &size) == ERROR_SUCCESS
        && theme < CODUA_THEME_COUNT) return static_cast<codua_chat_theme>(theme);
    return CODUA_THEME_CLASSIC;
}

struct PaletteField {
    const wchar_t* label;
    xui_color codua_chat_palette::* color;
};

// Keep this order stable for the RGB overrides stored in the registry.
constexpr PaletteField palette_fields[] = {
    {L"聊天背景", &codua_chat_palette::background},
    {L"侧栏背景", &codua_chat_palette::sidebar},
    {L"输入框背景", &codua_chat_palette::field},
    {L"边框", &codua_chat_palette::outline},
    {L"标题栏背景", &codua_chat_palette::title},
    {L"主要文字", &codua_chat_palette::heading},
    {L"发送按钮", &codua_chat_palette::send},
    {L"发送按钮文字", &codua_chat_palette::send_text},
    {L"用户消息气泡", &codua_chat_palette::user_bubble},
    {L"用户消息文字", &codua_chat_palette::user_text},
};
constexpr const wchar_t* palette_values[CODUA_THEME_COUNT] = {
    L"PaletteDark", L"PaletteLight", L"PaletteClassic",
};
constexpr DWORD default_color = 0xffffffff;
constexpr DWORD max_rgb = 0xffffff;
using PaletteOverrides = std::array<DWORD, std::size(palette_fields)>;

PaletteOverrides load_palette_overrides(codua_chat_theme theme, const wchar_t* key = settings_key)
{
    PaletteOverrides values{};
    DWORD size = sizeof(values);
    if (RegGetValueW(HKEY_CURRENT_USER, key, palette_values[theme], RRF_RT_REG_BINARY,
            nullptr, values.data(), &size) != ERROR_SUCCESS || size != sizeof(values)) {
        values.fill(default_color);
    }
    return values;
}

LSTATUS save_palette_overrides(codua_chat_theme theme, const PaletteOverrides& values,
                              const wchar_t* key = settings_key)
{
    return RegSetKeyValueW(HKEY_CURRENT_USER, key, palette_values[theme], REG_BINARY,
        values.data(), sizeof(values));
}

std::optional<DWORD> parse_palette_color(std::wstring_view text)
{
    if (text.empty()) return default_color;
    if (text.size() != 7 || text.front() != L'#') return std::nullopt;
    DWORD value = 0;
    for (const auto digit : text.substr(1)) {
        value <<= 4;
        if (digit >= L'0' && digit <= L'9') value |= digit - L'0';
        else if (digit >= L'a' && digit <= L'f') value |= digit - L'a' + 10;
        else if (digit >= L'A' && digit <= L'F') value |= digit - L'A' + 10;
        else return std::nullopt;
    }
    return value;
}

std::wstring format_palette_color(DWORD value)
{
    wchar_t text[8]{};
    std::swprintf(text, std::size(text), L"#%06lX", static_cast<unsigned long>(value));
    return text;
}

codua_chat_palette chat_palette(codua_chat_theme theme, const PaletteOverrides& values)
{
    auto colors = *codua_chat_colors(theme);
    for (size_t i = 0; i < values.size(); ++i) {
        const auto value = values[i];
        if (value > max_rgb) continue;
        const auto member = palette_fields[i].color;
        const auto color = xui_color{static_cast<uint8_t>(value >> 16),
            static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value), 255};
        colors.*member = color;
        if (member == &codua_chat_palette::heading) colors.theme.tree.text = color;
        if (member == &codua_chat_palette::send_text) colors.theme.button.text = color;
    }
    return colors;
}

void paint_control_text(HDC dc, HWND control, RECT bounds, std::wstring_view text, xui_color color, UINT alignment)
{
    xui_win32_paint_control_text(dc, control, bounds, text.data(), static_cast<int>(text.size()), color, alignment);
}

xui_win32_edit_frame sidebar_edit_frame(const codua_chat_palette& colors)
{
    return {colors.sidebar, colors.sidebar, colors.outline};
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

void paint_model_field(HWND combo, HDC dc, std::wstring_view label, const codua_chat_palette& colors)
{
    const bool enabled = IsWindowEnabled(combo);
    const auto text = enabled ? colors.theme.tree.text : colors.disabled;
    const UINT dpi = GetDpiForWindow(combo);
    RECT bounds{};
    GetClientRect(combo, &bounds);
    const auto fill = enabled ? colors.field : colors.sidebar;
    xui_win32_paint_rect(dc, bounds, colors.field, colors.field);
    xui_win32_paint_rounded_rect(dc, bounds, MulDiv(12, dpi, 96), fill, colors.outline);
    const int center_x = bounds.right - MulDiv(12, dpi, 96);
    const int center_y = bounds.bottom / 2;
    const int half = MulDiv(4, dpi, 96);
    xui_win32_paint_chevron(dc, {center_x, center_y}, half, false, text);
    bounds.left += MulDiv(8, dpi, 96);
    bounds.right = center_x - 2 * half;
    paint_control_text(dc, combo, bounds, label, text, DT_LEFT);
}

struct ModelListContext {
    HWND combo;
    HWND list;
    const codua_chat_palette* colors;
};

LRESULT CALLBACK model_list_proc(HWND list, UINT message, WPARAM wparam, LPARAM lparam,
                                 UINT_PTR id, DWORD_PTR context)
{
    const auto& model_list = *reinterpret_cast<const ModelListContext*>(context);
    const HWND combo = model_list.combo;
    if (message == WM_NCDESTROY) RemoveWindowSubclass(list, model_list_proc, id);
    const auto& colors = *model_list.colors;
    if (message == WM_ERASEBKGND) {
        RECT bounds{};
        GetClientRect(list, &bounds);
        const auto dc = reinterpret_cast<HDC>(wparam);
        xui_win32_paint_rect(dc, bounds, colors.field, colors.field);
        return 1;
    }
    if (message == WM_WINDOWPOSCHANGING) {
        xui_win32_fit_dropdown(list, combo, GetParent(combo), reinterpret_cast<WINDOWPOS*>(lparam));
    }
    const auto result = DefSubclassProc(list, message, wparam, lparam);
    if (message == WM_WINDOWPOSCHANGED) {
        const auto& position = *reinterpret_cast<const WINDOWPOS*>(lparam);
        if (position.flags & SWP_SHOWWINDOW) {
            xui_win32_round_popup(list, GetDpiForWindow(combo), popup_radius);
        } else if (position.flags & SWP_HIDEWINDOW) {
            SetWindowRgn(list, nullptr, FALSE);
        }
    }
    xui_win32_repaint_popup_outline(list, message, wparam, lparam, GetDpiForWindow(combo),
        {popup_radius, colors.field, colors.outline});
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
            const auto& colors = *reinterpret_cast<const codua_chat_palette*>(context);
            if (message == WM_PAINT) {
                PAINTSTRUCT paint{};
                paint_model_field(combo, BeginPaint(combo, &paint), label, colors);
                EndPaint(combo, &paint);
            } else {
                paint_model_field(combo, reinterpret_cast<HDC>(wparam), label, colors);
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

std::wstring windows_line_endings(std::wstring_view text)
{
    std::wstring lines;
    lines.reserve(text.size());
    for (wchar_t character : text) {
        if (character == L'\n' && (lines.empty() || lines.back() != L'\r')) lines.push_back(L'\r');
        lines.push_back(character);
    }
    return lines;
}

bool write_clipboard(HWND window, std::wstring_view text)
{
    const auto lines = windows_line_endings(text);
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

using SettingsFields = std::vector<std::wstring>;

SettingsFields settings_request(INTERNET_PORT port, const std::wstring& route, const SettingsFields& fields)
{
    using Handle = std::unique_ptr<void, decltype(&WinHttpCloseHandle)>;
    const Handle session(WinHttpOpen(L"Codua xui", WINHTTP_ACCESS_TYPE_NO_PROXY,
        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0), WinHttpCloseHandle);
    if (!session || !WinHttpSetTimeouts(session.get(), 1500, 1500, 1500, 1500)) return {};
    const Handle connection(WinHttpConnect(session.get(), L"127.0.0.1", port, 0), WinHttpCloseHandle);
    if (!connection) return {};
    const Handle request(WinHttpOpenRequest(connection.get(), L"POST", route.c_str(), nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0), WinHttpCloseHandle);
    if (!request) return {};
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    if (!WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled))) return {};
    std::string body;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i) body.push_back('\0');
        body += utf8_text(fields[i]);
    }
    const auto size = static_cast<DWORD>(body.size());
    if (!WinHttpSendRequest(request.get(), L"Content-Type: application/octet-stream\r\nX-Codua-Xui: 1",
            static_cast<DWORD>(-1), body.data(), size, size, 0) ||
        !WinHttpReceiveResponse(request.get(), nullptr)) return {};
    DWORD status = 0, status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_size, WINHTTP_NO_HEADER_INDEX) || status != 200) return {};
    std::string response;
    char buffer[16384];
    DWORD read = 0;
    do {
        if (!WinHttpReadData(request.get(), buffer, sizeof(buffer), &read) ||
            response.size() + read > 16 * 1024 * 1024) return {};
        response.append(buffer, read);
    } while (read);
    SettingsFields reply;
    size_t begin = 0;
    for (size_t i = 0; i <= response.size(); ++i) {
        if (i == response.size() || response[i] == '\0') {
            reply.push_back(wide_text(std::string_view(response).substr(begin, i - begin)));
            begin = i + 1;
        }
    }
    return reply;
}

struct SettingsDialog {
    struct Field {
        const wchar_t* label;
        std::wstring value;
        DWORD style = ES_AUTOHSCROLL;
        int height = 27;
        HWND control = nullptr;
    };
    const wchar_t* title;
    std::vector<Field> fields;
    const wchar_t* alternate = nullptr;
    const wchar_t* accept = L"保存";
    const wchar_t* apply = nullptr;
    std::function<void(WORD)> accessory{};
    std::function<bool(HWND, bool)> preview{};
    HFONT font = nullptr;
    const codua_chat_palette* colors = nullptr;
    HBRUSH sidebar_brush = nullptr;

    INT_PTR show(HWND parent, const codua_chat_palette& palette)
    {
        colors = &palette;
        sidebar_brush = CreateSolidBrush(xui_win32_color(colors->sidebar));
        if (!sidebar_brush) return -1;
        struct alignas(DWORD) {
            DLGTEMPLATE dialog;
            WORD menu, window_class, title;
        } layout{};
        layout.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
        layout.dialog.cx = 315;
        int height = 54;
        for (const auto& field : fields) height += field.height + 8;
        layout.dialog.cy = static_cast<short>(height / 2 + 10);
        const auto result = DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.dialog, parent, message,
            reinterpret_cast<LPARAM>(this));
        if (font) DeleteObject(std::exchange(font, nullptr));
        if (sidebar_brush) DeleteObject(std::exchange(sidebar_brush, nullptr));
        return result;
    }

    static INT_PTR CALLBACK message(HWND window, UINT code, WPARAM wparam, LPARAM lparam)
    {
        if (code == WM_INITDIALOG) {
            auto& form = *reinterpret_cast<SettingsDialog*>(lparam);
            SetWindowLongPtrW(window, DWLP_USER, lparam);
            SetWindowTextW(window, form.title);
            const auto background = xui_win32_color(form.colors->sidebar);
            const auto ink = xui_win32_color(form.colors->heading);
            const auto border = xui_win32_color(form.colors->outline);
            DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &background, sizeof(background));
            DwmSetWindowAttribute(window, DWMWA_TEXT_COLOR, &ink, sizeof(ink));
            DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &border, sizeof(border));
            const int dpi = GetDpiForWindow(window);
            const auto pixel = [dpi](int n) { return MulDiv(n, dpi, 96); };
            form.font = CreateFontW(-pixel(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
            const auto add = [&](const wchar_t* kind, const wchar_t* value, DWORD style, int id,
                int x, int y, int width, int height) {
                const auto child = CreateWindowExW(0, kind, value, WS_CHILD | WS_VISIBLE | style,
                    pixel(x), pixel(y), pixel(width), pixel(height), window,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
                const auto font = form.font ? form.font : GetStockObject(DEFAULT_GUI_FONT);
                SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
                return child;
            };
            int y = 14, id = 100;
            const auto edit_frame = sidebar_edit_frame(*form.colors);
            for (auto& field : form.fields) {
                add(L"STATIC", field.label, SS_CENTERIMAGE, 0, 14, y, 120, 27);
                const auto value = (field.style & ES_MULTILINE) ? windows_line_endings(field.value) : field.value;
                const xui_win32_edit_spec spec{field.label, value.c_str(), nullptr, WS_VISIBLE | field.style,
                    static_cast<UINT>(id++), (field.style & ES_READONLY) ? 0u : 16384u, &edit_frame};
                field.control = xui_win32_edit_create(window, GetModuleHandleW(nullptr),
                    {pixel(136), pixel(y), pixel(484), pixel(y + field.height)}, &spec);
                if (!field.control) {
                    EndDialog(window, -1);
                    return TRUE;
                }
                const auto font = form.font ? form.font : GetStockObject(DEFAULT_GUI_FONT);
                SendMessageW(field.control, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
                y += field.height + 8;
            }
            const DWORD button = WS_TABSTOP | BS_OWNERDRAW;
            if (form.alternate) add(L"BUTTON", form.alternate, button, IDRETRY, 14, y, 110, 28);
            if (form.apply) add(L"BUTTON", form.apply, button, IDYES, 136, y, 120, 28);
            const bool read_only = std::all_of(form.fields.begin(), form.fields.end(),
                [](const Field& field) { return (field.style & ES_READONLY) != 0; });
            const auto accept = add(L"BUTTON", form.accept, button, IDOK,
                read_only ? 402 : 310, y, 82, 28);
            if (!read_only) add(L"BUTTON", L"取消", button, IDCANCEL, 402, y, 82, 28);
            SendMessageW(window, DM_SETDEFID, IDOK, 0);
            RECT bounds{0, 0, pixel(498), pixel(y + 42)}, parent{};
            AdjustWindowRectExForDpi(&bounds, GetWindowLongW(window, GWL_STYLE), FALSE,
                GetWindowLongW(window, GWL_EXSTYLE), dpi);
            GetWindowRect(GetParent(window), &parent);
            const auto width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
            SetWindowPos(window, nullptr, parent.left + (parent.right - parent.left - width) / 2,
                parent.top + (parent.bottom - parent.top - height) / 2, width, height, SWP_NOZORDER);
            if (read_only) SetFocus(accept);
            return !read_only;
        }
        if (code == WM_CLOSE) { EndDialog(window, IDCANCEL); return TRUE; }
        auto* form_ptr = reinterpret_cast<SettingsDialog*>(GetWindowLongPtrW(window, DWLP_USER));
        if (!form_ptr) return FALSE;
        auto& form = *form_ptr;
        if (code == WM_CTLCOLORDLG || code == WM_CTLCOLOREDIT || code == WM_CTLCOLORSTATIC) {
            if (!form.sidebar_brush) return FALSE;
            const auto dc = reinterpret_cast<HDC>(wparam);
            SetBkColor(dc, xui_win32_color(form.colors->sidebar));
            SetTextColor(dc, xui_win32_color(form.colors->theme.tree.text));
            return reinterpret_cast<INT_PTR>(form.sidebar_brush);
        }
        if (code == WM_DRAWITEM) {
            const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
            if (item.CtlType != ODT_BUTTON) return FALSE;
            const auto& palette = *form.colors;
            const auto fill = item.itemState & ODS_SELECTED ? palette.theme.tree.selected : palette.theme.tree.hover;
            const auto border = item.itemState & ODS_FOCUS ? palette.theme.tree.indicator : palette.outline;
            xui_win32_paint_rect(item.hDC, item.rcItem, palette.sidebar, palette.sidebar);
            xui_win32_paint_rounded_rect(item.hDC, item.rcItem, MulDiv(8, GetDpiForWindow(window), 96), fill, border);
            wchar_t label[64]{};
            GetWindowTextW(item.hwndItem, label, static_cast<int>(std::size(label)));
            paint_control_text(item.hDC, item.hwndItem, item.rcItem, label, palette.heading, DT_CENTER);
            return TRUE;
        }
        if (code == WM_COMMAND && HIWORD(wparam) == EN_CHANGE && form.preview &&
                !form.fields.empty() && form.fields.back().control) {
            try { form.preview(window, false); }
            catch (...) { MessageBeep(MB_ICONWARNING); }
            return TRUE;
        }
        if (code != WM_COMMAND || (LOWORD(wparam) != IDOK && LOWORD(wparam) != IDCANCEL &&
                LOWORD(wparam) != IDRETRY && LOWORD(wparam) != IDYES)) return FALSE;
        if (form.accessory && (LOWORD(wparam) == IDRETRY || LOWORD(wparam) == IDYES)) {
            try { form.accessory(LOWORD(wparam)); }
            catch (...) { MessageBeep(MB_ICONWARNING); }
            return TRUE;
        }
        if (LOWORD(wparam) == IDOK) {
            try {
                if (form.preview) {
                    if (!form.preview(window, true)) return TRUE;
                } else {
                    for (auto& field : form.fields) {
                        if (field.style & ES_READONLY) continue;
                        const int length = GetWindowTextLengthW(field.control);
                        field.value.resize(length + 1);
                        field.value.resize(GetWindowTextW(field.control, field.value.data(), length + 1));
                    }
                }
            } catch (...) { EndDialog(window, -1); return TRUE; }
        }
        EndDialog(window, LOWORD(wparam));
        return TRUE;
    }
};

HIMAGELIST workspace_folder_images(UINT dpi)
{
    const int width = MulDiv(XUI_FOLDER_ICON_WIDTH + 3, dpi, 96);
    const int height = MulDiv(XUI_FOLDER_ICON_HEIGHT, dpi, 96);
    const auto display = GetDC(nullptr);
    if (!display) return nullptr;
    const auto surface = CreateCompatibleDC(display);
    const auto bitmap = CreateCompatibleBitmap(display, width, height);
    ReleaseDC(nullptr, display);
    if (!surface || !bitmap) {
        if (surface) DeleteDC(surface);
        if (bitmap) DeleteObject(bitmap);
        return nullptr;
    }

    const auto previous = SelectObject(surface, bitmap);
    constexpr xui_color transparent{255, 0, 255, 255};
    xui_win32_paint_rect(surface, {0, 0, width, height}, transparent, transparent);
    struct Paint { HDC surface; UINT dpi; } paint{surface, dpi};
    xui_renderer renderer{};
    renderer.context = &paint;
    renderer.fill_rectangle = [](void* context, xui_rect box, xui_color color) {
        const auto& state = *static_cast<Paint*>(context);
        const auto pixel = [&](float dip) { return MulDiv(static_cast<int>(dip), state.dpi, 96); };
        xui_win32_paint_rect(state.surface,
            {pixel(box.x), pixel(box.y), pixel(box.x + box.width), pixel(box.y + box.height)}, color, color);
    };
    xui_paint_folder_icon(&renderer, 0, 0);
    SelectObject(surface, previous);
    DeleteDC(surface);
    auto images = ImageList_Create(width, height, ILC_COLOR32 | ILC_MASK, 1, 0);
    if (images && ImageList_AddMasked(images, bitmap, xui_win32_color(transparent)) < 0) {
        ImageList_Destroy(images);
        images = nullptr;
    }
    DeleteObject(bitmap);
    return images;
}

class Demo {
    enum class Inspector { closed, workspace, models, tools, logs };

public:
    explicit Demo(bool self_test, std::filesystem::path history_path = {}, bool chat_test = false, INTERNET_PORT settings_port = 0)
        : self_test_(self_test), chat_test_(chat_test), history_path_(std::move(history_path)),
          settings_port_(settings_port), ui_(background)
    {
        if (!history_path_.empty()) {
            if (settings_port_) {
                const auto filename = history_path_.stem().wstring();
                constexpr std::wstring_view prefix = L"xui-history-";
                verify(filename.find(prefix) == 0, "Invalid xui settings route");
                settings_route_ = L"/xui/" + filename.substr(prefix.size());
            }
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
            const auto layout = load_chat_layout();
            xui_layout_error layout_error{};
            const xui_layout_events events{
                [](void*, xui_action_source source, xui_action_event type, const char* name) noexcept {
                    return source != XUI_ACTION_LUA &&
                        ((type == XUI_ACTION_SELECT && std::string_view(name) == "chat.history.open") ||
                         (type == XUI_ACTION_CLICK && std::string_view(name) == "chat.workspace.pick"));
                },
                [](void* context, const xui_layout_event* event) noexcept {
                    auto& app = *static_cast<Demo*>(context);
                    if (event->type == XUI_ACTION_CLICK) {
                        PostMessageW(app.window_, pick_workspace_message, 0, 0);
                        return;
                    }
                    const std::string_view row(event->node_id);
                    if (row.substr(0, 2) != "s:") return;
                    try {
                        app.chat_request(CODUA_CHAT_OPEN, event->node_id + 2);
                    } catch (...) { app.chat_error_ = std::current_exception(); }
                },
                this,
            };
            const bool built = codua_chat_build(&chat_, ui_.native_handle(), &events, layout.data(), layout.size(),
                &layout_error);
            if (!built && layout_error.message[0]) {
                std::string location = "chat.layout.json";
                if (layout_error.offset != SIZE_MAX) location += " at byte " + std::to_string(layout_error.offset);
                throw std::runtime_error(location + ": " + layout_error.message);
            }
            verify(built, "Could not build shared chat controls from chat.layout.json");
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
        if (controls_font_) DeleteObject(controls_font_);
        if (inspector_font_) DeleteObject(inspector_font_);
        if (workspace_images_) ImageList_Destroy(workspace_images_);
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
        for (size_t i = 0; i < palette_overrides_.size(); ++i) {
            if (history && !self_test_) palette_overrides_[i] = load_palette_overrides(static_cast<codua_chat_theme>(i));
            else palette_overrides_[i].fill(default_color);
        }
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
            const auto* specs = codua_chat_controls();
            for (std::size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
                controls_[i] = create_control(instance, static_cast<codua_chat_control>(i), specs[i]);
            }
            create_inspector_controls(instance);
            set_workspace(std::filesystem::current_path());
            verify(update_controls_font(GetDpiForWindow(window_)), "Could not set the chat control font");
            verify(xui_win32_create_tooltip(window_, controls_[CODUA_ACTIONS], instance, L"会话操作") != nullptr,
                "Could not create the conversation actions tooltip");
            const auto& colors = colors_;
            editor_scrollbar_.reset(xui_win32_edit_scrollbar_create(controls_[CODUA_EDITOR], instance,
                {colors.field, colors.theme.tree.indicator, colors.disabled}));
            verify(editor_scrollbar_ != nullptr, "Could not create the composer scrollbar");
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
        if (history) {
            check(xui_d3d11_set_han_fallback(renderer, L"Noto Sans SC"), "Set the chat's Chinese font fallback");
        }
        if (session_) {
            const auto layout = xui_d3d11_wrapped_text_layout(renderer_.get());
            verify(xui_tree_set_text_layout(ui_.native_handle(), chat_.transcript, &layout),
                "Could not enable transcript wrapping and selection");
            std::ofstream wrap(history_wrap_path_, std::ios::binary);
            wrap << "user-bubbles\nmarkdown-blocks\n";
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
        verify_native_slot();
    }

    void verify_native_slot()
    {
        xui::Ui layout(background);
        layout.resize(100, 100);
        const auto panel = layout.add_panel(xui::Ui::root, {10, 12, 20, 24}, background);
        const auto slot = layout.add_panel(panel, {5, 6, 25, 30}, background);
        const auto input = CreateWindowExW(0, L"EDIT", L"", WS_CHILD, 0, 0, 0, 0,
            window_, nullptr, GetModuleHandleW(nullptr), nullptr);
        verify(input != nullptr, "Could not create an edit control for the layout slot");
        const auto focused = GetFocus();
        verify(xui_win32_sync_slot(input, layout.native_handle(), slot, 144), "Could not sync a visible slot");
        RECT bounds{};
        verify(GetWindowRect(input, &bounds), "Could not read the native control bounds");
        MapWindowPoints(nullptr, window_, reinterpret_cast<POINT*>(&bounds), 2);
        verify(bounds.left == 23 && bounds.top == 27 && bounds.right == 46 && bounds.bottom == 54,
            "Native slot must apply clipping and DPI scaling");
        verify((GetWindowLongW(input, GWL_STYLE) & WS_VISIBLE) && GetFocus() == focused,
            "A visible slot must show its control without changing focus");
        verify(xui_set_visible(layout.native_handle(), panel, false) &&
            xui_win32_sync_slot(input, layout.native_handle(), slot, 144) &&
            !(GetWindowLongW(input, GWL_STYLE) & WS_VISIBLE), "Hiding a parent slot must hide its control");
        verify(xui_set_visible(layout.native_handle(), panel, true) &&
            xui_win32_sync_slot(input, layout.native_handle(), slot, 144) &&
            (GetWindowLongW(input, GWL_STYLE) & WS_VISIBLE), "Showing a slot must restore its control");
        DestroyWindow(input);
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
        const auto bar = xui_win32_edit_scrollbar_window(editor_scrollbar_.get());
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
            verify_chat_theme(*codua_chat_colors(theme));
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
        verify_personal_palette();
        SetWindowTextW(editor, L"");
        verify(!scrollbar_visible(), "Clearing the editor must hide the scrollbar");
        if (chat_test_) {
            for (const auto theme : {CODUA_THEME_LIGHT, CODUA_THEME_DARK, CODUA_THEME_CLASSIC}) {
                apply_chat_theme(theme);
                verify_classic_controls();
            }
            verify_rounded_chat_menu([this] { SendMessageW(controls_[CODUA_CLASSIC_MENU], BM_CLICK, 0, 0); });
            verify_rounded_chat_menu([this] { choose_chat_theme(); });
        }
        verify(control_text(controls_[CODUA_CLASSIC_TAB]) == model_label(controls_[CODUA_MODELS],
            SendMessageW(controls_[CODUA_MODELS], CB_GETCURSEL, 0, 0)), "The active tab must display the selected model");
        SendMessageW(controls_[CODUA_CLASSIC_SIDEBAR], BM_CLICK, 0, 0);
        verify(!sidebar_visible_ && !(GetWindowLongW(controls_[CODUA_SEARCH], GWL_STYLE) & WS_VISIBLE),
            "The title bar button must hide the history sidebar");
        SendMessageW(controls_[CODUA_CLASSIC_SIDEBAR], BM_CLICK, 0, 0);
        verify(sidebar_visible_ && (GetWindowLongW(controls_[CODUA_SEARCH], GWL_STYLE) & WS_VISIBLE),
            "The title bar button must restore the history sidebar");
        verify_history_splitter();
        SendMessageW(controls_[CODUA_CLASSIC_COLLAPSE], BM_CLICK, 0, 0);
        verify(history_collapsed_, "The history disclosure button must collapse the groups");
        SendMessageW(controls_[CODUA_CLASSIC_COLLAPSE], BM_CLICK, 0, 0);
        verify(!history_collapsed_, "The history disclosure button must expand the groups");
        verify(welcome_visible_ && (GetWindowLongW(controls_[CODUA_START_PROJECT], GWL_STYLE) & WS_VISIBLE) &&
            !(GetWindowLongW(editor, GWL_STYLE) & WS_BORDER), "Classic layout must show the openers and a borderless editor");
        verify(named_edit_has_frame(controls_[CODUA_SEARCH], sidebar_edit_frame(colors_)),
            "Classic search must show the common rounded edit frame");
        SendMessageW(controls_[CODUA_START_PROJECT], BM_CLICK, 0, 0);
        verify(control_text(editor) == L"请介绍当前项目的结构、主要模块和运行方式。" &&
            !*codua_chat_get_state(session_.get()).pending_id, "The starter must fill the draft without sending");
        apply_chat_theme(CODUA_THEME_DARK);
        verify(welcome_visible_ && (GetWindowLongW(controls_[CODUA_START_PROJECT], GWL_STYLE) & WS_VISIBLE) &&
            !(GetWindowLongW(editor, GWL_STYLE) & WS_BORDER), "The welcome layout must stay visible across themes");
        verify(named_edit_has_frame(controls_[CODUA_SEARCH], sidebar_edit_frame(colors_)),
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
        if (message.wParam == VK_F5 && inspector_ == Inspector::workspace) {
            if (!(message.lParam & (1L << 30))) refresh_workspace();
            return true;
        }
        if (message.wParam == VK_ESCAPE && inspector_ != Inspector::closed &&
                (message.hwnd == inspector_tree_ || message.hwnd == inspector_action_ || message.hwnd == inspector_close_)) {
            set_inspector(Inspector::closed);
            return true;
        }
        xui_input_event event{};
        if (!xui_win32_key_event(message.message, message.wParam, message.lParam, &event)) return false;
        if (event.data.key.code == XUI_KEY_C && event.modifiers == XUI_MOD_CONTROL &&
            xui_tree_copy_text(ui_.native_handle(), chat_.transcript, nullptr, 0)) {
            return event.data.key.repeat || copy_transcript();
        }
        const auto state = codua_chat_get_state(session_.get());
        const bool handled = xui_dispatch_button_shortcut(&send_action_, &event, state.send == CODUA_CHAT_SEND_READY);
        if (auto error = std::exchange(chat_error_, {})) std::rethrow_exception(error);
        return handled;
    }

    static LRESULT CALLBACK chat_edit_proc(HWND control, UINT message, WPARAM wparam, LPARAM lparam,
                                          UINT_PTR id, DWORD_PTR context)
    {
        auto& app = *reinterpret_cast<Demo*>(context);
        if (message == WM_SETFOCUS || message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN ||
            (message == WM_KEYDOWN && wparam != VK_CONTROL && wparam != VK_SHIFT && wparam != VK_MENU)) {
            app.clear_transcript_selection();
        }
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
                        app.colors_.secondary, DT_LEFT);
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
        if (session_ && handle_history_splitter(message, wparam, lparam)) {
            return message == WM_SETCURSOR ? TRUE : 0;
        }
        const bool primary_down = message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK;
        input_.preserve_pointer_focus = primary_down && transcript_contains({GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
        if (session_ && ((primary_down && !input_.preserve_pointer_focus) ||
            (message == WM_PARENTNOTIFY && LOWORD(wparam) == WM_LBUTTONDOWN))) clear_transcript_selection();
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
            if (wparam == MSGF_MENU && test_rounded_menu_) {
                const HWND popup = reinterpret_cast<HWND>(lparam);
                RECT bounds{};
                verify(GetWindowRect(popup, &bounds), "Could not inspect the chat menu");
                const auto region = CreateRectRgn(0, 0, 0, 0);
                rounded_menu_verified_ = region && GetWindowRgn(popup, region) == COMPLEXREGION &&
                    !PtInRegion(region, 0, 0) && PtInRegion(region, (bounds.right - bounds.left) / 2, 0);
                if (region) DeleteObject(region);
                verify_popup_outline(popup, bounds);
                EndMenu();
                return 0;
            }
            return DefWindowProcW(window_, message, wparam, lparam);
        case WM_ERASEBKGND:
            return 1;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORLISTBOX:
            if (field_brush_) {
                const auto& colors = colors_;
                const auto dc = reinterpret_cast<HDC>(wparam);
                const auto control = reinterpret_cast<HWND>(lparam);
                const bool search = control && (control == controls_[CODUA_SEARCH] ||
                    control == inspector_title_ || control == inspector_description_);
                SetBkColor(dc, xui_win32_color(search ? colors.sidebar : colors.field));
                SetTextColor(dc, xui_win32_color(colors.theme.tree.text));
                return reinterpret_cast<LRESULT>(search ? search_brush_ : field_brush_);
            }
            return DefWindowProcW(window_, message, wparam, lparam);
        case WM_DRAWITEM: {
            const auto& item = *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam);
            if (field_brush_ && paint_chat_control(item)) return TRUE;
            return DefWindowProcW(window_, message, wparam, lparam);
        }
        case WM_MEASUREITEM: {
            auto& item = *reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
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
        case focus_composer_message:
            if (IsWindowEnabled(controls_[CODUA_EDITOR])) SetFocus(controls_[CODUA_EDITOR]);
            return 0;
        case pick_workspace_message:
            pick_workspace();
            return 0;
        case WM_NOTIFY:
            if (inspector_tree_ && reinterpret_cast<const NMHDR*>(lparam)->hwndFrom == inspector_tree_) {
                return inspector_notification(*reinterpret_cast<NMHDR*>(lparam));
            }
            return DefWindowProcW(window_, message, wparam, lparam);
        case WM_COMMAND:
            if (inspector_close_ && reinterpret_cast<HWND>(lparam) == inspector_close_ && HIWORD(wparam) == BN_CLICKED) {
                set_inspector(Inspector::closed);
                return 0;
            }
            if (inspector_action_ && reinterpret_cast<HWND>(lparam) == inspector_action_ && HIWORD(wparam) == BN_CLICKED) {
                refresh_inspector(true);
                return 0;
            }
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
                xui_win32_edit_scrollbar_sync(editor_scrollbar_.get());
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
            if (controls_font_) update_controls_font(HIWORD(wparam));
            const auto* suggested = reinterpret_cast<const RECT*>(lparam);
            SetWindowPos(window_, nullptr, suggested->left, suggested->top,
                suggested->right - suggested->left, suggested->bottom - suggested->top,
                SWP_NOACTIVATE | SWP_NOZORDER);
            if (controls_font_) layout_composer();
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
            if (wparam == 2 && test_rounded_menu_) {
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
                    if (inspector_ == Inspector::tools && tools_refresh_at_ && GetTickCount64() >= tools_refresh_at_) {
                        show_tools_catalog(settings_request(settings_port_, settings_route_, {L"tools"}));
                    }
                    if (inspector_ == Inspector::logs && log_refresh_at_ && GetTickCount64() >= log_refresh_at_) {
                        refresh_log_catalog();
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

    void clear_transcript_selection()
    {
        const auto ui = ui_.native_handle();
        if (!xui_tree_copy_text(ui, chat_.transcript, nullptr, 0)) return;
        xui_tree_clear_text_selection(ui, chat_.transcript);
        InvalidateRect(window_, nullptr, FALSE);
    }

    bool transcript_contains(POINT local) const
    {
        xui_rect bounds{};
        if (!session_ || !xui_get_visible_bounds(ui_.native_handle(), chat_.transcript_frame, &bounds)) return false;
        const float scale = window_dpi() / 96.0f;
        const float x = local.x / scale, y = local.y / scale;
        return x >= bounds.x && x < bounds.x + bounds.width && y >= bounds.y && y < bounds.y + bounds.height;
    }

    bool transcript_context_menu(POINT screen)
    {
        if (screen.x == -1 && screen.y == -1) {
            if (!xui_tree_copy_text(ui_.native_handle(), chat_.transcript, nullptr, 0)) return false;
            xui_rect bounds{};
            if (!xui_get_visible_bounds(ui_.native_handle(), chat_.transcript_frame, &bounds)) return false;
            const float scale = window_dpi() / 96.0f;
            screen = {std::lround(bounds.x * scale), std::lround(bounds.y * scale)};
            if (!ClientToScreen(window_, &screen)) return false;
        } else {
            POINT local = screen;
            if (!ScreenToClient(window_, &local) || !transcript_contains(local)) return false;
        }
        if (!xui_tree_copy_text(ui_.native_handle(), chat_.transcript, nullptr, 0)) return true;
        const auto command = show_chat_menu(screen, {{1, L"复制", false}});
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

    bool handle_history_splitter(UINT message, WPARAM wparam, LPARAM position)
    {
        auto& drag = chat_.history_splitter;
        if (drag.dragging) {
            if (message == WM_MOUSEMOVE) {
                const float scale = window_dpi() / 96.0f;
                if (codua_chat_drag_history(&chat_, ui_.native_handle(),
                    {GET_X_LPARAM(position) / scale, GET_Y_LPARAM(position) / scale})) {
                    layout_composer();
                    InvalidateRect(window_, nullptr, FALSE);
                }
                return true;
            }
            if (message == WM_LBUTTONUP || message == WM_CANCELMODE || message == WM_CAPTURECHANGED ||
                message == WM_KILLFOCUS || (message == WM_ACTIVATE && LOWORD(wparam) == WA_INACTIVE)) {
                xui_splitter_cancel(&drag);
                if (message != WM_CAPTURECHANGED && GetCapture() == window_) ReleaseCapture();
                return message == WM_LBUTTONUP || message == WM_CAPTURECHANGED;
            }
        }

        if (message != WM_SETCURSOR && message != WM_LBUTTONDOWN && message != WM_LBUTTONDBLCLK) return false;
        POINT point{GET_X_LPARAM(position), GET_Y_LPARAM(position)};
        if (message == WM_SETCURSOR) {
            if (LOWORD(position) != HTCLIENT || !GetCursorPos(&point)) return false;
            ScreenToClient(window_, &point);
        }
        const float scale = window_dpi() / 96.0f;
        const xui_point logical{point.x / scale, point.y / scale};
        if (!drag.dragging) {
            xui_rect bounds{};
            if (!codua_chat_history_splitter(&chat_, ui_.native_handle(), &bounds)) return false;
            if (message == WM_SETCURSOR) {
                if (!xui_splitter_hit(bounds, logical)) return false;
            } else {
                if (!xui_splitter_begin(&drag, bounds, logical)) return false;
                SetCapture(window_);
                if (GetCapture() != window_) xui_splitter_cancel(&drag);
            }
        }
        SetCursor(LoadCursor(nullptr, IDC_SIZEWE));
        return true;
    }

    void verify_history_splitter()
    {
        xui_rect splitter{}, moved{};
        auto ui = ui_.native_handle();
        verify(codua_chat_history_splitter(&chat_, ui, &splitter), "The history divider must be visible");
        const float initial = chat_.history_width;
        RECT search_before{}, editor_before{}, search_after{}, editor_after{};
        GetWindowRect(controls_[CODUA_SEARCH], &search_before);
        GetWindowRect(controls_[CODUA_EDITOR], &editor_before);
        const xui::Point press{splitter.x + splitter.width / 2, splitter.y + 20};
        send_pointer(WM_LBUTTONDOWN, press);
        verify(GetCapture() == window_ && chat_.history_splitter.dragging, "The history divider must capture the mouse");
        send_pointer(WM_MOUSEMOVE, {press.x + 45, press.y - 50});
        send_pointer(WM_LBUTTONUP, {press.x + 45, press.y - 50});
        GetWindowRect(controls_[CODUA_SEARCH], &search_after);
        GetWindowRect(controls_[CODUA_EDITOR], &editor_after);
        verify(GetCapture() != window_ && !chat_.history_splitter.dragging &&
            codua_chat_history_splitter(&chat_, ui, &moved) && moved.x > splitter.x + 40 &&
            search_after.right > search_before.right && editor_after.left > editor_before.left,
            "Dragging history must move the divider and reflow native controls");
        send_pointer(WM_LBUTTONDOWN, {moved.x + moved.width / 2, press.y});
        SendMessageW(window_, WM_CANCELMODE, 0, 0);
        verify(GetCapture() != window_ && !chat_.history_splitter.dragging, "Cancel must release the divider capture");
        send_pointer(WM_LBUTTONDOWN, {moved.x + moved.width / 2, press.y});
        SendMessageW(window_, WM_ACTIVATE, WA_INACTIVE, 0);
        verify(GetCapture() != window_ && !chat_.history_splitter.dragging,
            "Deactivation must release the divider capture");
        send_pointer(WM_LBUTTONDOWN, {moved.x + moved.width / 2, press.y});
        sidebar_visible_ = false;
        layout_composer();
        verify(GetCapture() != window_ && !chat_.history_splitter.dragging,
            "Hiding the divider must release its capture");
        sidebar_visible_ = true;
        layout_composer();
        codua_chat_resize_history(&chat_, ui, initial);
        layout_composer();
    }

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

    UINT show_chat_menu(POINT screen, std::initializer_list<xui_win32_popup_menu_item> items,
                        UINT alignment = TPM_LEFTALIGN)
    {
        const auto& colors = colors_;
        return xui_win32_popup_menu_show(window_, controls_[CODUA_CLASSIC_MENU], screen, alignment,
            items.begin(), items.size(), {{popup_radius, colors.field, colors.outline},
                colors.theme.tree.selected, colors.theme.tree.hover, colors.theme.tree.text});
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
        const float scale = window_dpi() / 96.0f;
        xui_rect title{}, sidebar{}, menu{}, workspace{};
        if (xui_get_visible_bounds(ui_.native_handle(), chat_.title_bar, &title) &&
            xui_get_bounds(ui_.native_handle(), chat_.control_slots[CODUA_CLASSIC_SIDEBAR], &sidebar) &&
            xui_get_bounds(ui_.native_handle(), chat_.control_slots[CODUA_CLASSIC_MENU], &menu)) {
            const float x = point.x / scale, y = point.y / scale;
            if (xui_get_visible_bounds(ui_.native_handle(), chat_.workspace, &workspace) &&
                x >= workspace.x && x < workspace.x + workspace.width &&
                y >= workspace.y && y < workspace.y + workspace.height) return HTCLIENT;
            if (y >= title.y && y < title.y + title.height && x >= sidebar.x + sidebar.width && x < menu.x)
                return HTCAPTION;
        }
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

    void create_inspector_controls(HINSTANCE instance)
    {
        INITCOMMONCONTROLSEX common{sizeof(common), ICC_TREEVIEW_CLASSES};
        verify(InitCommonControlsEx(&common), "Could not initialize the workspace tree");
        const auto create = [&](const wchar_t* kind, const wchar_t* caption, DWORD style) {
            HWND control = CreateWindowExW(0, kind, caption, WS_CHILD | style, 0, 0, 0, 0,
                window_, nullptr, instance, nullptr);
            verify(control != nullptr, "Could not create a workspace control");
            return control;
        };
        inspector_title_ = create(L"STATIC", L"工作区文件", SS_CENTERIMAGE);
        inspector_description_ = create(L"STATIC", L"", SS_CENTERIMAGE | SS_PATHELLIPSIS);
        inspector_action_ = create(L"BUTTON", L"", WS_TABSTOP | BS_OWNERDRAW);
        inspector_close_ = create(L"BUTTON", L"×", WS_TABSTOP | BS_OWNERDRAW);
        verify(xui_win32_create_tooltip(window_, inspector_close_, instance, L"关闭面板") != nullptr,
            "Could not create the inspector close tooltip");
        inspector_tree_ = create(WC_TREEVIEWW, L"", WS_TABSTOP | TVS_HASBUTTONS | TVS_LINESATROOT |
            TVS_SHOWSELALWAYS | TVS_FULLROWSELECT | TVS_NOHSCROLL);
        TreeView_SetUnicodeFormat(inspector_tree_, TRUE);
        apply_inspector_theme();
    }

    void apply_inspector_theme()
    {
        if (!inspector_tree_) return;
        const auto& colors = colors_;
        TreeView_SetBkColor(inspector_tree_, xui_win32_color(colors.sidebar));
        TreeView_SetTextColor(inspector_tree_, xui_win32_color(colors.theme.tree.text));
        TreeView_SetLineColor(inspector_tree_, xui_win32_color(colors.secondary));
    }

    float inspector_width() const
    {
        xui_rect bounds{};
        if (inspector_ != Inspector::closed) xui_get_bounds(ui_.native_handle(), chat_.inspector, &bounds);
        return bounds.width;
    }

    bool history_visible(float width) const
    {
        return sidebar_visible_ && (inspector_ == Inspector::closed || width - inspector_width() >= 800.0f);
    }

    void layout_inspector(UINT dpi)
    {
        if (!inspector_tree_) return;
        const HWND controls[CODUA_INSPECTOR_CONTROL_COUNT]{
            inspector_title_, inspector_action_, inspector_close_, inspector_description_, inspector_tree_
        };
        for (std::size_t i = 0; i < CODUA_INSPECTOR_CONTROL_COUNT; ++i) {
            const bool allowed = i != CODUA_INSPECTOR_ACTION || inspector_ == Inspector::tools || inspector_ == Inspector::logs;
            const auto slot = allowed ? chat_.inspector_slots[i] : XUI_INVALID_WIDGET;
            xui_win32_sync_slot(controls[i], ui_.native_handle(), slot, dpi);
        }
    }

    void set_workspace(std::filesystem::path root)
    {
        if (root.empty()) root = std::filesystem::current_path();
        std::error_code error;
        const auto absolute = std::filesystem::absolute(root, error);
        root = (error ? root : absolute).lexically_normal();
        if (root == workspace_root_) return;
        workspace_root_ = std::move(root);
        const auto name = workspace_root_.filename().empty() ? workspace_root_.wstring() : workspace_root_.filename().wstring();
        verify(xui_set_text(ui_.native_handle(), chat_.workspace, utf8_text(name).c_str()), "Could not set the workspace name");
        if (inspector_ == Inspector::workspace) refresh_workspace();
    }

    void pick_workspace()
    {
        if (!session_ || *codua_chat_get_state(session_.get()).pending_id) return;
        const struct ComApartment {
            HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
        } apartment;
        HRESULT result = apartment.result;
        ComPtr<IFileOpenDialog> dialog;
        if (SUCCEEDED(result)) result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(dialog.GetAddressOf()));
        FILEOPENDIALOGOPTIONS options{};
        if (SUCCEEDED(result)) result = dialog->GetOptions(&options);
        if (SUCCEEDED(result)) result = dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
        if (SUCCEEDED(result)) {
            dialog->SetTitle(L"选择工作区目录");
            ComPtr<IShellItem> initial;
            if (SUCCEEDED(SHCreateItemFromParsingName(workspace_root_.c_str(), nullptr, IID_PPV_ARGS(initial.GetAddressOf()))))
                dialog->SetFolder(initial.Get());
            result = dialog->Show(window_);
        }
        if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
        ComPtr<IShellItem> selected;
        if (SUCCEEDED(result)) result = dialog->GetResult(selected.GetAddressOf());
        PWSTR path = nullptr;
        if (SUCCEEDED(result)) result = selected->GetDisplayName(SIGDN_FILESYSPATH, &path);
        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> directory(path, CoTaskMemFree);
        if (SUCCEEDED(result) && directory) {
            chat_request(CODUA_CHAT_WORKSPACE, utf8_text(directory.get()).c_str());
        } else {
            xui_set_text(ui_.native_handle(), chat_.activity, "无法打开目录选择器。");
            InvalidateRect(window_, nullptr, FALSE);
        }
    }

    bool add_workspace_children(HTREEITEM parent, const std::filesystem::path& relative)
    {
        std::error_code error;
        std::vector<WorkspaceEntry> children;
        const auto directory = workspace_root_ / relative;
        for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
            const DWORD attributes = GetFileAttributesW(it->path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) continue;
            const bool is_directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            children.push_back({relative / it->path().filename(), is_directory,
                is_directory && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT)});
        }
        std::sort(children.begin(), children.end(), [](const WorkspaceEntry& a, const WorkspaceEntry& b) {
            if (a.directory != b.directory) return a.directory;
            const auto& left = a.relative.native();
            const auto& right = b.relative.native();
            const auto compared = CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE);
            return compared == CSTR_EQUAL ? left < right : compared == CSTR_LESS_THAN;
        });
        for (auto& child : children) {
            auto name = child.relative.filename().wstring();
            workspace_entries_.push_back(std::move(child));
            TVINSERTSTRUCTW insert{};
            insert.hParent = parent;
            insert.hInsertAfter = TVI_LAST;
            insert.item.mask = TVIF_TEXT | TVIF_CHILDREN | TVIF_PARAM | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
            insert.item.pszText = name.data();
            insert.item.cChildren = workspace_entries_.back().expandable ? 1 : 0;
            insert.item.lParam = static_cast<LPARAM>(workspace_entries_.size());
            insert.item.iImage = insert.item.iSelectedImage = workspace_entries_.back().directory ? 0 : I_IMAGENONE;
            const auto item = reinterpret_cast<HTREEITEM>(
                SendMessageW(inspector_tree_, TVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&insert)));
            if (item && insert.item.cChildren && workspace_expanded_[workspace_root_].count(workspace_entries_.back().relative)) {
                TreeView_Expand(inspector_tree_, item, TVE_EXPAND);
            }
        }
        return !error;
    }

    void refresh_workspace()
    {
        SendMessageW(inspector_tree_, WM_SETREDRAW, FALSE, 0);
        TreeView_DeleteAllItems(inspector_tree_);
        TreeView_SetImageList(inspector_tree_, workspace_images_, TVSIL_NORMAL);
        workspace_entries_.clear();
        SetWindowTextW(inspector_description_, workspace_root_.c_str());
        const bool readable = add_workspace_children(TVI_ROOT, {});
        if (workspace_entries_.empty()) {
            TVINSERTSTRUCTW message{};
            message.hParent = TVI_ROOT;
            message.hInsertAfter = TVI_LAST;
            message.item.mask = TVIF_TEXT | TVIF_IMAGE | TVIF_SELECTEDIMAGE;
            message.item.iImage = message.item.iSelectedImage = I_IMAGENONE;
            wchar_t empty[] = L"（空目录）", unavailable[] = L"（无法读取工作区）";
            message.item.pszText = readable ? empty : unavailable;
            SendMessageW(inspector_tree_, TVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&message));
        }
        SendMessageW(inspector_tree_, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(inspector_tree_, nullptr, TRUE);
    }

    void activate_inspector_item(HTREEITEM item, bool mouse = false)
    {
        TVITEMW selected{};
        selected.mask = TVIF_PARAM;
        selected.hItem = item;
        if (!item || !SendMessageW(inspector_tree_, TVM_GETITEMW, 0, reinterpret_cast<LPARAM>(&selected)) || !selected.lParam) return;
        const auto index = static_cast<size_t>(selected.lParam - 1);
        if (inspector_ == Inspector::models) {
            if (index == 0) edit_model({});
            else if (index <= model_keys_.size()) edit_model(model_keys_[index - 1]);
            return;
        }
        if (inspector_ == Inspector::tools) {
            if (!index) edit_mcp({});
            else if (index <= tool_rows_.size()) activate_tool_row(tool_rows_[index - 1]);
            return;
        }
        if (inspector_ == Inspector::logs) {
            if (index < log_ids_.size()) inspect_api_log(log_ids_[index]);
            return;
        }
        const auto& entry = workspace_entries_[index];
        if (entry.directory) {
            if (entry.expandable) {
                const auto state = TreeView_GetItemState(inspector_tree_, item, TVIS_EXPANDED);
                const auto relative = entry.relative;
                if (TreeView_Expand(inspector_tree_, item, state & TVIS_EXPANDED ? TVE_COLLAPSE : TVE_EXPAND)) {
                    auto& expanded = workspace_expanded_[workspace_root_];
                    if (state & TVIS_EXPANDED) expanded.erase(relative);
                    else expanded.insert(relative);
                }
            }
            return;
        }
        const HWND editor = controls_[CODUA_EDITOR];
        if (!IsWindowEnabled(editor)) return;
        const auto input = control_text(editor);
        const auto relative = entry.relative.generic_wstring();
        const auto reference = relative.find_first_of(L" \t") == std::wstring::npos ?
            L"@" + relative + L" " : L"@\"" + relative + L"\" ";
        const bool separate = !input.empty() && input.find_last_not_of(L" \t\r\n") == input.size() - 1;
        const auto suffix = (separate ? L" " : L"") + reference;
        SendMessageW(editor, EM_SETSEL, input.size(), input.size());
        SendMessageW(editor, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(suffix.c_str()));
        // The tree control still processes the mouse click after NM_CLICK returns.
        if (mouse) PostMessageW(window_, focus_composer_message, 0, 0);
        else SetFocus(editor);
    }

    LRESULT inspector_notification(NMHDR& notification)
    {
        if (notification.code == NM_CUSTOMDRAW) {
            auto& item = reinterpret_cast<NMTVCUSTOMDRAW&>(notification);
            if (item.nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (item.nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                const auto& colors = colors_;
                const auto node = reinterpret_cast<HTREEITEM>(item.nmcd.dwItemSpec);
                const bool selected = node == TreeView_GetSelection(inspector_tree_);
                item.clrText = xui_win32_color(colors.theme.tree.text);
                item.clrTextBk = xui_win32_color(selected ? colors.theme.tree.selected : colors.sidebar);
                item.nmcd.uItemState &= ~(CDIS_SELECTED | CDIS_FOCUS);
                return CDRF_NEWFONT;
            }
        }
        if (inspector_ == Inspector::workspace && notification.code == TVN_ITEMEXPANDINGW) {
            const auto& event = reinterpret_cast<const NMTREEVIEWW&>(notification);
            if (!event.itemNew.lParam) return 0;
            auto& entry = workspace_entries_[static_cast<size_t>(event.itemNew.lParam - 1)];
            if (event.action == TVE_EXPAND && !entry.loaded) {
                const auto relative = entry.relative;
                entry.loaded = true;
                add_workspace_children(event.itemNew.hItem, relative);
                if (!TreeView_GetChild(inspector_tree_, event.itemNew.hItem)) {
                    TVITEMW empty{};
                    empty.mask = TVIF_CHILDREN;
                    empty.hItem = event.itemNew.hItem;
                    SendMessageW(inspector_tree_, TVM_SETITEMW, 0, reinterpret_cast<LPARAM>(&empty));
                    return TRUE;
                }
            }
        } else if (inspector_ == Inspector::workspace && notification.code == TVN_ITEMEXPANDEDW) {
            const auto& event = reinterpret_cast<const NMTREEVIEWW&>(notification);
            if (!event.itemNew.lParam) return 0;
            const auto& relative = workspace_entries_[static_cast<size_t>(event.itemNew.lParam - 1)].relative;
            auto& expanded = workspace_expanded_[workspace_root_];
            if (event.action == TVE_EXPAND) expanded.insert(relative);
            else if (event.action == TVE_COLLAPSE) expanded.erase(relative);
        } else if (notification.code == NM_CLICK) {
            const auto cursor = GetMessagePos();
            TVHITTESTINFO hit{};
            hit.pt = {GET_X_LPARAM(cursor), GET_Y_LPARAM(cursor)};
            ScreenToClient(inspector_tree_, &hit.pt);
            TreeView_HitTest(inspector_tree_, &hit);
            if (hit.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT)) activate_inspector_item(hit.hItem, true);
        } else if (notification.code == TVN_KEYDOWN) {
            const auto& event = reinterpret_cast<const NMTVKEYDOWN&>(notification);
            if (event.wVKey == VK_RETURN) activate_inspector_item(TreeView_GetSelection(inspector_tree_));
        }
        return 0;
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
        const auto relative = std::filesystem::path(filename).lexically_relative(workspace_root_);
        const auto quoted = L"@\"" + (relative.empty() ? std::wstring(filename) : relative.wstring()) + L"\" ";
        const HWND editor = controls_[CODUA_EDITOR];
        SetFocus(editor);
        SendMessageW(editor, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(quoted.c_str()));
    }

    void toggle_inspector(Inspector panel)
    {
        set_inspector(inspector_ == panel ? Inspector::closed : panel);
    }

    void set_inspector(Inspector panel)
    {
        inspector_ = panel;
        if (panel != Inspector::workspace) TreeView_SetImageList(inspector_tree_, nullptr, TVSIL_NORMAL);
        log_catalog_.clear();
        layout_composer();
        if (inspector_ != Inspector::closed) refresh_inspector();
        else SetFocus(IsWindowEnabled(controls_[CODUA_EDITOR]) ? controls_[CODUA_EDITOR] : window_);
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    HTREEITEM add_inspector_item(const std::wstring& label, LPARAM data = 0, HTREEITEM parent = TVI_ROOT)
    {
        TVINSERTSTRUCTW insert{};
        insert.hParent = parent;
        insert.hInsertAfter = TVI_LAST;
        insert.item.mask = TVIF_TEXT | TVIF_PARAM;
        insert.item.pszText = const_cast<wchar_t*>(label.c_str());
        insert.item.lParam = data;
        return reinterpret_cast<HTREEITEM>(
            SendMessageW(inspector_tree_, TVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&insert)));
    }

    SettingsFields query_settings(const SettingsFields& fields)
    {
        auto result = settings_request(settings_port_, settings_route_, fields);
        if (result.empty() || result[0] != L"ok") {
            const auto summary = result.size() > 1 ? result[1].c_str() : L"无法连接 xui 设置服务。";
            MessageBoxW(window_, summary, L"Codua", MB_OK | MB_ICONWARNING);
            return {};
        }
        return result;
    }

    void refresh_inspector(bool from_button = false)
    {
        if (inspector_ == Inspector::workspace) {
            SetWindowTextW(inspector_title_, L"工作区文件");
            refresh_workspace();
        } else if (inspector_ == Inspector::models) {
            SetWindowTextW(inspector_title_, L"模型设置");
            SetWindowTextW(inspector_description_, L"选择模型查看或修改配置");
            show_model_catalog(query_settings({L"models", active_model_key()}), false);
        } else if (inspector_ == Inspector::tools) {
            SetWindowTextW(inspector_action_, L"重连");
            SetWindowTextW(inspector_title_, L"工具与 MCP");
            const auto request = from_button ? SettingsFields{L"mcp-reload", L"", L"", L"", L"", L"", L"",
                std::to_wstring(selected_profile())} : SettingsFields{L"tools"};
            show_tools_catalog(query_settings(request));
        } else if (inspector_ == Inspector::logs) {
            SetWindowTextW(inspector_action_, L"清空");
            SetWindowTextW(inspector_title_, L"API 请求记录");
            SetWindowTextW(inspector_description_, L"点击查看请求和响应");
            if (!from_button) refresh_log_catalog();
            else if (MessageBoxW(window_, L"清空本次运行的 API 请求记录？", L"API 请求记录",
                MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
                show_log_catalog(query_settings({L"log-clear"}));
            }
        }
    }

    std::wstring active_model_key() const
    {
        const auto selected = selected_profile();
        return selected > 0 && selected <= model_keys_.size() ? model_keys_[selected - 1] : L"";
    }

    void show_model_catalog(const SettingsFields& rows, bool update_combo)
    {
        if (rows.size() < 2 || rows.size() % 2) return;
        TreeView_DeleteAllItems(inspector_tree_);
        add_inspector_item(L"+ 添加模型", 1);
        const auto combo = controls_[CODUA_MODELS];
        if (update_combo) SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        model_keys_.clear();
        for (size_t i = 2; i < rows.size(); i += 2) {
            model_keys_.push_back(rows[i + 1]);
            add_inspector_item(rows[i], static_cast<LPARAM>(model_keys_.size() + 1));
            if (update_combo) SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(rows[i].c_str()));
        }
        if (update_combo) {
            SendMessageW(combo, CB_SETCURSEL, std::max(0L, std::wcstol(rows[1].c_str(), nullptr, 10) - 1), 0);
            sync_model_tab();
        }
    }

    void edit_model(const std::wstring& key)
    {
        const auto current = key.empty() ? SettingsFields(11) : query_settings({L"model-read", key});
        if (current.size() != 11) return;
        const bool remove = current[8] == L"delete", restore = current[8] == L"restore";
        const auto details = key.empty() ? L"" : current[7] + L" · " + current[5] + L" " + current[6];
        const auto proxy_hint = current[9].empty() ? L"代理" : L"代理（空则保留）";
        SettingsDialog form{key.empty() ? L"添加模型" : L"模型配置", {
            {L"显示名称", current[1]}, {L"服务地址", current[2]}, {L"模型名称", current[3]},
            {L"协议（空则自动）", current[4]}, {current[10] == L"1" ? L"Token（已设置）" : L"Token", L"", ES_PASSWORD | ES_AUTOHSCROLL},
            {proxy_hint, L""}, {L"来源 / 鉴权", details, ES_READONLY | ES_AUTOHSCROLL}}};
        form.alternate = remove ? L"删除模型" : restore ? L"恢复配置文件" : nullptr;
        if (!key.empty()) form.apply = L"在当前会话使用";
        const auto result = form.show(window_, colors_);
        if (result == IDYES) {
            const auto found = std::find(model_keys_.begin(), model_keys_.end(), key);
            if (found != model_keys_.end() && IsWindowEnabled(controls_[CODUA_MODELS])) {
                SendMessageW(controls_[CODUA_MODELS], CB_SETCURSEL, found - model_keys_.begin(), 0);
                sync_model_tab();
            }
        } else if (result == IDRETRY &&
                MessageBoxW(window_, remove ? L"删除此模型配置？" : L"清除对此模型的覆盖设置？",
                    L"模型设置", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
            show_model_catalog(query_settings({remove ? L"model-delete" : L"model-restore", key,
                L"", L"", L"", L"", L"", L"", active_model_key()}), true);
        } else if (result == IDOK) {
            SettingsFields fields{key.empty() ? L"model-add" : L"model-save", key};
            for (size_t i = 0; i < 6; ++i) fields.push_back(form.fields[i].value);
            fields.push_back(active_model_key());
            show_model_catalog(query_settings(fields), true);
        }
    }

    struct ToolRow { std::wstring kind, name, text; };

    void show_tools_catalog(const SettingsFields& fields)
    {
        if (fields.size() < 2 || fields[0] != L"ok" || (fields.size() - 2) % 3) {
            tools_refresh_at_ = 0;
            EnableWindow(inspector_action_, TRUE);
            return;
        }
        const bool connecting = fields[1] == L"connecting";
        tools_refresh_at_ = connecting ? GetTickCount64() + 750 : 0;
        EnableWindow(inspector_action_, !connecting);
        SetWindowTextW(inspector_description_, connecting ? L"正在连接 MCP 服务器…" : L"点击查看工具和服务器");
        TreeView_DeleteAllItems(inspector_tree_);
        tool_rows_.clear();
        add_inspector_item(L"+ 添加 MCP 服务器", 1);
        const auto servers = add_inspector_item(L"MCP 服务器");
        const auto builtin = add_inspector_item(L"内置工具");
        HTREEITEM last_server = nullptr;
        for (size_t i = 2; i < fields.size(); i += 3) {
            const auto& kind = fields[i];
            const auto& name = fields[i + 1];
            const auto& label = fields[i + 2];
            if (kind == L"remote") {
                if (last_server) add_inspector_item(label, 0, last_server);
                continue;
            }
            tool_rows_.push_back({kind, name, label});
            const auto data = static_cast<LPARAM>(tool_rows_.size() + 1);
            if (kind == L"builtin") add_inspector_item(name, data, builtin);
            else if (kind == L"mcp") last_server = add_inspector_item(label, data, servers);
            else add_inspector_item(label, data);
        }
        TreeView_Expand(inspector_tree_, servers, TVE_EXPAND);
        TreeView_Expand(inspector_tree_, builtin, TVE_EXPAND);
    }

    void activate_tool_row(ToolRow row)
    {
        if (row.kind == L"mcp") {
            edit_mcp(row.name);
        } else {
            SettingsDialog form{row.name.empty() ? L"MCP 配置" : row.name.c_str(), {
                {L"详情", row.text, ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL, 240}}};
            form.accept = L"关闭";
            form.show(window_, colors_);
        }
    }

    void edit_mcp(const std::wstring& name)
    {
        const auto data = name.empty() ? SettingsFields{L"ok", L"", L"http", L"", L"[]", L"user", L"0"} :
            query_settings({L"mcp-read", name});
        if (data.size() != 7) return;
        const bool project = data[5] == L"project";
        const DWORD style = ES_AUTOHSCROLL | (project ? ES_READONLY : 0);
        SettingsDialog form{project ? L"项目 MCP 服务器（.mcp.json）" : L"MCP 服务器", {
            {L"名称", data[1], style}, {L"http / sse / stdio", data[2], style},
            {L"服务地址或命令", data[3], style}, {L"命令参数 JSON", data[4], style},
            {data[6] == L"1" ? L"变量/请求头（已配置）" : L"变量 / 请求头 JSON", L"", style}}};
        form.alternate = !project && !name.empty() ? L"删除服务器" : nullptr;
        form.accept = project ? L"关闭" : L"保存并加载";
        const auto result = form.show(window_, colors_);
        if (project) return;
        if (result == IDOK) {
            SettingsFields fields{L"mcp-save", name};
            for (const auto& field : form.fields) fields.push_back(field.value);
            fields.push_back(std::to_wstring(selected_profile()));
            show_tools_catalog(query_settings(fields));
        } else if (result == IDRETRY &&
                MessageBoxW(window_, L"删除此 MCP 服务器？", L"工具与 MCP", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
            show_tools_catalog(query_settings({L"mcp-delete", name, L"", L"", L"", L"", L"",
                std::to_wstring(selected_profile())}));
        }
    }

    void refresh_log_catalog()
    {
        show_log_catalog(settings_request(settings_port_, settings_route_, {L"logs"}));
    }

    void show_log_catalog(const SettingsFields& fields)
    {
        const bool waiting = *codua_chat_get_state(session_.get()).pending_id;
        if (fields.size() < 2 || fields.size() % 2 || fields[0] != L"ok") {
            log_refresh_at_ = waiting ? GetTickCount64() + 800 : 0;
            SetWindowTextW(inspector_description_, L"无法读取请求记录");
            return;
        }
        log_refresh_at_ = waiting || fields[1] == L"pending" ? GetTickCount64() + 800 : 0;
        SetWindowTextW(inspector_description_, L"点击查看请求和响应");
        EnableWindow(inspector_action_, fields.size() > 2);
        if (fields == log_catalog_) return;
        log_catalog_ = fields;
        TreeView_DeleteAllItems(inspector_tree_);
        log_ids_.clear();
        for (size_t i = 2; i < fields.size(); i += 2) {
            log_ids_.push_back(fields[i]);
            add_inspector_item(fields[i + 1], static_cast<LPARAM>(log_ids_.size()));
        }
        if (log_ids_.empty()) add_inspector_item(L"（暂无请求记录）");
    }

    void inspect_api_log(std::wstring id)
    {
        const auto data = query_settings({L"log-read", id});
        if (data.size() != 4) return;
        const DWORD read_only = ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL;
        SettingsDialog form{L"API 请求详情", {
            {L"概要", data[1], read_only, 108},
            {L"请求预览", data[2], read_only, 144},
            {L"响应预览", data[3], read_only, 144}}};
        form.accept = L"关闭";
        form.alternate = L"复制请求";
        form.apply = L"复制响应";
        form.accessory = [&](WORD result) {
            const auto body = query_settings({result == IDRETRY ? L"log-request" : L"log-response", id});
            if (body.size() == 2 && !write_clipboard(window_, body[1])) MessageBeep(MB_ICONWARNING);
        };
        form.show(window_, colors_);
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
        const auto command = show_chat_menu({window.right - MulDiv(4, GetDpiForWindow(window_), 96), button.bottom},
            {{1, L"工作区文件", false}, {2, L"模型设置", false}, {3, L"工具与 MCP", false},
             {4, L"API 请求记录", false}, {5, L"外观设置", false}}, TPM_RIGHTALIGN);
        if (command == 1) {
            toggle_inspector(Inspector::workspace);
        } else if (command == 2) {
            toggle_inspector(Inspector::models);
        } else if (command == 3) {
            toggle_inspector(Inspector::tools);
        } else if (command == 4) {
            toggle_inspector(Inspector::logs);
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
        const auto& colors = colors_;
        if (button == controls_[CODUA_CLASSIC_CLOSE]) {
            xui_win32_paint_close_button(&item, {colors.title, colors.theme.tree.selected, colors.heading, colors.disabled});
            return true;
        }
        const bool pressed = (item.itemState & ODS_SELECTED) != 0;
        const bool focused = (item.itemState & ODS_FOCUS) != 0;
        const bool enabled = (item.itemState & ODS_DISABLED) == 0;
        const bool sidebar_icon = button == controls_[CODUA_CLASSIC_SIDEBAR];
        const bool menu_icon = button == controls_[CODUA_CLASSIC_MENU];
        const bool active_tab = button == controls_[CODUA_CLASSIC_TAB];
        const bool actions_button = button == controls_[CODUA_ACTIONS];
        const bool capsule = active_tab || button == controls_[CODUA_SEND] ||
            button == controls_[CODUA_START_PROJECT] || button == controls_[CODUA_START_FEATURE] ||
            button == controls_[CODUA_START_DEBUG];
        const bool in_title = sidebar_icon || menu_icon ||
            button == controls_[CODUA_CLASSIC_MINIMIZE] || button == controls_[CODUA_CLASSIC_MAXIMIZE];
        const bool inspector_button = button == inspector_action_ || button == inspector_close_;
        const bool in_sidebar = button == controls_[CODUA_CLASSIC_COLLAPSE] || inspector_button;
        if (!capsule && !in_title && !in_sidebar && !actions_button && button != controls_[CODUA_CLASSIC_ATTACH]) return false;

        const bool icon_button = in_title || actions_button;
        const xui_color base = in_title ? colors.title : in_sidebar ? colors.sidebar :
            actions_button ? colors.background : colors.field;
        if (icon_button) {
            xui_win32_paint_icon_button(&item, {base, colors.theme.tree.selected, colors.theme.tree.indicator});
        } else {
            const auto fill = pressed && !capsule ? colors.theme.tree.selected : base;
            xui_win32_paint_rect(item.hDC, item.rcItem, fill, fill);
        }
        RECT text = item.rcItem;
        const UINT dpi = GetDpiForWindow(button);
        if (capsule) {
            const auto surface = button == controls_[CODUA_SEND] && enabled ? colors.send :
                pressed ? colors.theme.tree.selected : colors.theme.tree.hover;
            xui_win32_paint_rounded_rect(item.hDC, text, MulDiv(18, dpi, 96), surface,
                active_tab && focused ? colors.theme.tree.indicator : surface);
        }
        if (active_tab) {
            RECT line = item.rcItem;
            line.left += MulDiv(6, dpi, 96);
            line.right -= MulDiv(6, dpi, 96);
            line.top = line.bottom - MulDiv(2, dpi, 96);
            xui_win32_paint_rect(item.hDC, line, colors.heading, colors.heading);
            text.left += MulDiv(18, dpi, 96);
        }
        const auto ink = button == controls_[CODUA_SEND] && enabled ? colors.send_text : colors.heading;
        if (sidebar_icon || menu_icon || actions_button) {
            const POINT center{(text.left + text.right) / 2, (text.top + text.bottom) / 2};
            const int width = MulDiv(sidebar_icon ? 16 : actions_button ? 2 : 3, dpi, 96);
            const int height = MulDiv(sidebar_icon || actions_button ? 2 : 3, dpi, 96);
            const int step = MulDiv(actions_button ? 5 : 6, dpi, 96);
            xui_win32_paint_three_marks(item.hDC, center, width, height, step, enabled ? ink : colors.disabled);
        } else if (button == controls_[CODUA_SEND] && control_text(button) == L"⬆") {
            const POINT center{(text.left + text.right) / 2, (text.top + text.bottom) / 2};
            xui_win32_paint_chevron(item.hDC, center, MulDiv(5, dpi, 96), true,
                enabled ? ink : colors.disabled);
        } else {
            paint_control_text(item.hDC, button, text, control_text(button), enabled ? ink : colors.disabled,
                active_tab ? DT_LEFT : DT_CENTER);
        }
        if (focused && !active_tab && !icon_button) DrawFocusRect(item.hDC, &item.rcItem);
        return true;
    }

    bool paint_chat_control(const DRAWITEMSTRUCT& item) const
    {
        if (item.CtlType != ODT_BUTTON && item.CtlType != ODT_COMBOBOX) return false;
        const auto& colors = colors_;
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
            xui_win32_paint_rect(item.hDC, item.rcItem, fill,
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
                xui_win32_clip_popup_client(model_list_.list, item.hDC, dpi, popup_radius);
            }
            if (selected) {
                xui_win32_paint_rect(item.hDC, item.rcItem, colors.field, colors.field);
                RECT highlight = item.rcItem;
                InflateRect(&highlight, -MulDiv(3, dpi, 96), -MulDiv(2, dpi, 96));
                xui_win32_paint_rounded_rect(item.hDC, highlight, MulDiv(12, dpi, 96), fill, outline);
            } else {
                xui_win32_paint_rect(item.hDC, item.rcItem, fill, outline);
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

    HWND create_control(HINSTANCE instance, codua_chat_control id, const codua_control_spec& spec)
    {
        DWORD styles = WS_CHILD | WS_TABSTOP;
        if (spec.visible) styles |= WS_VISIBLE;
        const wchar_t* window_type = nullptr;
        switch (spec.kind) {
        case CODUA_FIELD:
            styles |= ES_AUTOHSCROLL;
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
        HWND control;
        if (window_type) {
            control = CreateWindowExW(0, window_type, label.c_str(), styles,
                0, 0, 0, 0, window_, nullptr, instance, nullptr);
        } else {
            const auto name = wide_text(codua_chat_control_name(id));
            const auto placeholder = spec.placeholder ? wide_text(spec.placeholder) : std::wstring{};
            const auto frame = id == CODUA_SEARCH ? sidebar_edit_frame(colors_) :
                xui_win32_edit_frame{colors_.background, colors_.field, colors_.outline};
            const xui_win32_edit_spec edit{name.c_str(), label.c_str(), spec.placeholder ? placeholder.c_str() : nullptr,
                styles, 0, static_cast<UINT>(spec.text_limit), spec.kind == CODUA_FIELD ? &frame : nullptr};
            control = xui_win32_edit_create(window_, instance, {}, &edit);
        }
        verify(control, "Could not create a chat control");
        if (id == CODUA_CLASSIC_CLOSE) {
            verify(xui_win32_attach_close_button(control), "Could not configure the window close button");
        }
        if (spec.kind == CODUA_CHOICES) {
            verify(SetWindowSubclass(control, model_field_proc, 0, reinterpret_cast<DWORD_PTR>(&colors_)),
                "Could not style the model field");
            COMBOBOXINFO info{};
            info.cbSize = sizeof(info);
            verify(GetComboBoxInfo(control, &info), "Could not find the model list");
            model_list_ = {control, info.hwndList, &colors_};
            verify(SetWindowSubclass(info.hwndList, model_list_proc, 0, reinterpret_cast<DWORD_PTR>(&model_list_)),
                "Could not place the model list");
        }
        if (spec.kind == CODUA_FIELD || spec.kind == CODUA_MULTILINE) {
            verify(SetWindowSubclass(control, chat_edit_proc, 0, reinterpret_cast<DWORD_PTR>(this)),
                "Could not track IME composition");
        }
        EnableWindow(control, spec.enabled);
        return control;
    }

    bool update_controls_font(UINT dpi)
    {
        if (controls_font_ && controls_font_dpi_ == dpi) return true;
        // Match the Segoe UI face used by the DirectWrite renderer at 14 DIPs.
        const auto make_font = [dpi](DWORD quality) {
            return CreateFontW(-MulDiv(14, dpi, 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, quality, DEFAULT_PITCH, L"Segoe UI");
        };
        const HFONT font = make_font(CLEARTYPE_QUALITY);
        if (!font) return false;
        // Use grayscale at the inspector so its text, like the DirectWrite history, has no RGB fringes.
        const HFONT inspector_font = make_font(ANTIALIASED_QUALITY);
        if (!inspector_font) {
            DeleteObject(font);
            return false;
        }
        const auto images = workspace_folder_images(dpi);
        if (!images) {
            DeleteObject(inspector_font);
            DeleteObject(font);
            return false;
        }
        for (const auto control : controls_) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
        for (const auto control : {inspector_title_, inspector_description_, inspector_action_, inspector_close_, inspector_tree_}) {
            if (control) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(inspector_font), TRUE);
        }
        TreeView_SetItemHeight(inspector_tree_, MulDiv(24, dpi, 96));
        if (const auto previous = std::exchange(controls_font_, font)) DeleteObject(previous);
        if (const auto previous = std::exchange(inspector_font_, inspector_font)) DeleteObject(previous);
        if (inspector_ == Inspector::workspace) TreeView_SetImageList(inspector_tree_, images, TVSIL_NORMAL);
        if (const auto previous = std::exchange(workspace_images_, images)) ImageList_Destroy(previous);
        controls_font_dpi_ = dpi;
        return true;
    }

    void layout_composer()
    {
        RECT client{};
        GetClientRect(window_, &client);
        const UINT dpi = GetDpiForWindow(window_);
        const float scale = dpi / 96.0f;
        xui_rect bounds[CODUA_CONTROL_COUNT]{};
        welcome_visible_ = show_welcome();
        const float width = client.right / scale;
        const bool was_dragging = chat_.history_splitter.dragging;
        codua_chat_layout(&chat_, ui_.native_handle(), width, client.bottom / scale, bounds,
            welcome_visible_, history_visible(width), inspector_ != Inspector::closed);
        if (was_dragging && !chat_.history_splitter.dragging && GetCapture() == window_) ReleaseCapture();
        const auto pixel = [scale](float value) { return static_cast<int>(std::lround(value * scale)); };
        for (std::size_t i = 0; i < CODUA_CONTROL_COUNT; ++i) {
            auto box = bounds[i];
            if (i == CODUA_MODELS) {
                SendMessageW(controls_[i], CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), pixel(box.height) - 4);
                SendMessageW(controls_[i], CB_SETITEMHEIGHT, 0, pixel(26));
                box.height = 300;
            } else if (i == CODUA_EDITOR) {
                SendMessageW(controls_[i], EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                    MAKELPARAM(pixel(8), pixel(XUI_SCROLLBAR_GUTTER + 4)));
            }
            // Rename controls and the actions button are shown by show_rename.
            xui_win32_place_control(controls_[i], box, dpi, i >= CODUA_START_PROJECT || i == CODUA_SEARCH);
        }
        xui_win32_edit_scrollbar_layout(editor_scrollbar_.get());
        layout_inspector(dpi);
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
        const bool updated = codua_chat_history_show(history_.get(), ui_.native_handle(), chat_.history,
            state.current_id, search.query.empty() ? nullptr : match, &search);
        if (search.error) std::rethrow_exception(search.error);
        verify(updated, "Could not refresh Codua history");
        if (window_) InvalidateRect(window_, nullptr, FALSE);
    }

    void apply_chat_theme(codua_chat_theme theme)
    {
        apply_chat_theme(theme, palette_overrides_[theme]);
    }

    void apply_chat_theme(codua_chat_theme theme, const PaletteOverrides& overrides)
    {
        const auto colors = chat_palette(theme, overrides);
        const HBRUSH brush = CreateSolidBrush(xui_win32_color(colors.field));
        verify(brush != nullptr, "Could not create the chat field brush");
        const HBRUSH search_brush = CreateSolidBrush(xui_win32_color(colors.sidebar));
        if (!search_brush || !codua_chat_apply_palette(&chat_, ui_.native_handle(), theme, &colors)) {
            DeleteObject(brush);
            if (search_brush) DeleteObject(search_brush);
            throw std::runtime_error("Could not apply the chat theme");
        }
        if (field_brush_) DeleteObject(field_brush_);
        if (search_brush_) DeleteObject(search_brush_);
        field_brush_ = brush;
        search_brush_ = search_brush;
        theme_ = theme;
        colors_ = colors;
        xui_win32_edit_set_frame(controls_[CODUA_SEARCH], sidebar_edit_frame(colors));
        xui_win32_edit_set_frame(controls_[CODUA_RENAME], {colors.background, colors.field, colors.outline});
        apply_inspector_theme();
        xui_win32_edit_scrollbar_set_colors(editor_scrollbar_.get(),
            {colors.field, colors.theme.tree.indicator, colors.disabled});
        const auto caption = xui_win32_color(colors.background);
        const auto caption_text = xui_win32_color(colors.theme.tree.text);
        const auto border = xui_win32_color(colors.outline);
        DwmSetWindowAttribute(window_, DWMWA_CAPTION_COLOR, &caption, sizeof(caption));
        DwmSetWindowAttribute(window_, DWMWA_TEXT_COLOR, &caption_text, sizeof(caption_text));
        DwmSetWindowAttribute(window_, DWMWA_BORDER_COLOR, &border, sizeof(border));
        RedrawWindow(window_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    void verify_chat_theme(const codua_chat_palette& colors)
    {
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
            verify(GetObjectW(brush, sizeof(info), &info) && info.lbColor == xui_win32_color(expected) &&
                fill == xui_win32_color(expected) && text == xui_win32_color(colors.theme.tree.text),
                "Native edit must use the selected theme");
        };
        check_field(controls_[CODUA_EDITOR], colors.field);
        check_field(controls_[CODUA_SEARCH], colors.sidebar);
    }

    static bool named_edit_has_frame(HWND edit, xui_win32_edit_frame frame)
    {
        if (!edit || (GetWindowLongW(edit, GWL_STYLE) & WS_BORDER) ||
                (GetWindowLongW(edit, GWL_EXSTYLE) & WS_EX_CLIENTEDGE)) return false;
        RECT bounds{};
        if (!GetWindowRect(edit, &bounds)) return false;
        const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
        const auto screen = GetDC(edit);
        if (!screen) return false;
        const auto dc = CreateCompatibleDC(screen);
        const auto bitmap = CreateCompatibleBitmap(screen, width, height);
        ReleaseDC(edit, screen);
        bool matches = false;
        if (dc && bitmap) {
            const auto previous = SelectObject(dc, bitmap);
            SendMessageW(edit, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_NONCLIENT);
            matches = GetPixel(dc, 0, 0) == xui_win32_color(frame.surround) &&
                GetPixel(dc, width / 2, 0) == xui_win32_color(frame.outline) &&
                GetPixel(dc, width / 2, 2) == xui_win32_color(frame.fill);
            SelectObject(dc, previous);
        }
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        return matches;
    }

    void verify_personal_palette()
    {
        const auto saved_theme = theme_;
        const auto theme = CODUA_THEME_CLASSIC;
        const auto defaults = palette_overrides_[theme];
        auto overrides = defaults;
        verify(parse_palette_color(L"#aAbB00") == 0xaabb00 && parse_palette_color(L"") == default_color &&
            !parse_palette_color(L"#3456") && !parse_palette_color(L"#12x456"),
            "Palette input must accept RGB colors or a blank default");
        verify(xui_win32_edit_find(window_, L"search") == controls_[CODUA_SEARCH] &&
            xui_win32_edit_find(window_, L"editor") == controls_[CODUA_EDITOR] &&
            xui_win32_edit_find(window_, L"rename") == controls_[CODUA_RENAME],
            "Chat edits must be created and found by their layout names");
        overrides[0] = 0x214365;
        overrides[2] = 0x123456;
        overrides[5] = 0xe8eeff;
        const auto key = L"Software\\CoduaXuiPaletteTest-" + std::to_wstring(GetCurrentProcessId()) +
            L"-" + std::to_wstring(GetTickCount64());
        const auto delete_key = [](const wchar_t* path) { RegDeleteKeyW(HKEY_CURRENT_USER, path); };
        const std::unique_ptr<const wchar_t, decltype(delete_key)> cleanup(key.c_str(), delete_key);
        const auto edit_palette = [&](UINT_PTR action) {
            verify(SetTimer(window_, action, USER_TIMER_MINIMUM, [](HWND owner, UINT, UINT_PTR id, DWORD) {
                const HWND dialog = GetLastActivePopup(owner);
                if (dialog == owner || !GetDlgItem(dialog, 100)) return;
                KillTimer(owner, id);
                const auto& app = *reinterpret_cast<const Demo*>(GetWindowLongPtrW(owner, GWLP_USERDATA));
                const auto edit = xui_win32_edit_find(dialog, palette_fields[0].label);
                if (edit != GetDlgItem(dialog, 100) ||
                        !named_edit_has_frame(edit, sidebar_edit_frame(app.colors_))) {
                    SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
                    return;
                }
                wchar_t initial[16]{}, sidebar[16]{};
                GetDlgItemTextW(dialog, 100, initial, static_cast<int>(std::size(initial)));
                GetDlgItemTextW(dialog, 101, sidebar, static_cast<int>(std::size(sidebar)));
                if (std::wstring_view(initial) != (id == 12 ? L"#214365" : L"#FDFDFD") ||
                        std::wstring_view(sidebar) != L"#F8F6F6") {
                    SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
                    return;
                }
                if (id == 12) {
                    SendMessageW(dialog, WM_COMMAND, IDRETRY, 0);
                    wchar_t restored[16]{};
                    GetDlgItemTextW(dialog, 100, restored, static_cast<int>(std::size(restored)));
                    if (std::wstring_view(restored) != L"#FDFDFD") {
                        SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
                        return;
                    }
                } else {
                    SetDlgItemTextW(dialog, 100, L"#214365");
                    SetDlgItemTextW(dialog, 102, L"#123456");
                    SetDlgItemTextW(dialog, 105, L"#E8EEFF");
                }
                const auto background = id == 12 ? codua_chat_colors(app.theme_)->background :
                    xui_color{0x21, 0x43, 0x65, 255};
                const bool previewed = xui_win32_color(app.colors_.background) == xui_win32_color(background);
                SendMessageW(dialog, WM_COMMAND, previewed && id != 10 ? IDOK : IDCANCEL, 0);
            }) != 0, "Could not time the personal palette dialog test");
            edit_chat_palette(key.c_str());
            KillTimer(window_, action);
        };
        apply_chat_theme(theme);
        edit_palette(10);
        verify(load_palette_overrides(theme, key.c_str()) == defaults,
            "Cancel must leave personal preferences unchanged");
        verify_chat_theme(*codua_chat_colors(theme));
        edit_palette(11);
        verify(load_palette_overrides(theme, key.c_str()) == overrides &&
            load_palette_overrides(CODUA_THEME_DARK, key.c_str()) == defaults,
            "Personal colors must persist separately for each theme");
        auto expected = *codua_chat_colors(theme);
        expected.background = {0x21, 0x43, 0x65, 255};
        expected.field = {0x12, 0x34, 0x56, 255};
        expected.theme.tree.text = {0xe8, 0xee, 0xff, 255};
        apply_chat_theme(CODUA_THEME_DARK);
        verify_chat_theme(*codua_chat_colors(CODUA_THEME_DARK));
        apply_chat_theme(theme);
        verify_chat_theme(expected);
        edit_palette(12);
        verify(load_palette_overrides(theme, key.c_str()) == defaults,
            "Restoring defaults must clear personal colors");
        verify_chat_theme(*codua_chat_colors(theme));
        apply_chat_theme(saved_theme);
    }

    void verify_classic_controls()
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
        row.hwndItem = controls_[CODUA_ACTIONS];
        row.itemState = 0;
        const bool actions_painted = SendMessageW(window_, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&row)) == TRUE;
        const auto& colors = colors_;
        const int step = MulDiv(5, dpi, 96);
        const int dot_size = MulDiv(2, dpi, 96);
        bool has_dots = true;
        for (int i = -1; i <= 1; ++i) {
            has_dots &= GetPixel(dc, width / 2, height / 2 + i * step) == xui_win32_color(colors.heading);
        }
        has_dots &= GetPixel(dc, width / 2, height / 2 + step / 2) == xui_win32_color(colors.background);
        has_dots &= GetPixel(dc, width / 2 + dot_size - dot_size / 2, height / 2) == xui_win32_color(colors.background);
        const auto actions_idle_edge = GetPixel(dc, width / 2, 0);
        row.itemState = ODS_SELECTED;
        const bool pressed_painted = SendMessageW(window_, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&row)) == TRUE;
        const auto actions_pressed_edge = GetPixel(dc, width / 2, 0);
        row.hwndItem = controls_[CODUA_CLASSIC_MENU];
        const bool menu_pressed_painted = SendMessageW(window_, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&row)) == TRUE;
        const auto menu_pressed_edge = GetPixel(dc, width / 2, 0);

        row.hwndItem = controls_[CODUA_CLASSIC_CLOSE];
        row.itemState = 0;
        SendMessageW(row.hwndItem, WM_MOUSEMOVE, 0, MAKELPARAM(1, 1));
        const bool close_hover_painted = SendMessageW(window_, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&row)) == TRUE;
        const auto close_hover_fill = GetPixel(dc, 0, 0);
        SendMessageW(row.hwndItem, WM_MOUSELEAVE, 0, 0);
        const bool close_normal_painted = SendMessageW(window_, WM_DRAWITEM, 0, reinterpret_cast<LPARAM>(&row)) == TRUE;
        const auto close_normal_fill = GetPixel(dc, 0, 0);
        SelectObject(dc, previous);
        DeleteObject(bitmap);
        DeleteDC(dc);
        verify(painted && corner == xui_win32_color(colors.field) && center == xui_win32_color(colors.theme.tree.selected),
            "The selected model must have a rounded highlight");
        verify(tab_painted && tab_corner == xui_win32_color(colors.field),
            "The pressed and focused tab must keep its corners clear");
        verify(actions_painted && has_dots && control_text(controls_[CODUA_ACTIONS]) == L"会话操作",
            "The conversation actions button must show three dots and retain its label");
        verify(actions_idle_edge == xui_win32_color(colors.background) && pressed_painted && menu_pressed_painted &&
            actions_pressed_edge == xui_win32_color(colors.theme.tree.indicator) && actions_pressed_edge == menu_pressed_edge,
            "The menu buttons must share the outline that appears when pressed");
        verify(close_hover_painted && close_hover_fill == RGB(196, 43, 28) &&
            close_normal_painted && close_normal_fill == xui_win32_color(colors.title),
            "The main close button must turn red on hover and restore the title color on leave");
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
        const auto outline = xui_win32_color(colors_.outline);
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

    template<typename OpenMenu>
    void verify_rounded_chat_menu(OpenMenu open_menu)
    {
        test_rounded_menu_ = true;
        rounded_menu_verified_ = false;
        verify(SetTimer(window_, 2, 600, nullptr) != 0, "Could not time the chat menu test");
        open_menu();
        KillTimer(window_, 2);
        test_rounded_menu_ = false;
        verify(rounded_menu_verified_, "The chat menu must open with rounded corners");
    }

    void edit_chat_palette(const wchar_t* registry_key = settings_key)
    {
        const auto theme = theme_;
        const auto original = palette_overrides_[theme];
        auto previewed = original;
        const auto dialog_colors = colors_;
        const auto& defaults = *codua_chat_colors(theme);
        SettingsDialog form{L"编辑当前配色（留空使用默认）", {}};
        PaletteOverrides default_values{};
        for (size_t i = 0; i < original.size(); ++i) {
            const auto& field = palette_fields[i];
            const auto color = defaults.*field.color;
            default_values[i] = rgb({color.r, color.g, color.b});
            form.fields.push_back({field.label,
                format_palette_color(original[i] <= max_rgb ? original[i] : default_values[i])});
        }
        bool resetting = false;
        form.preview = [&](HWND dialog, bool saving) {
            if (resetting) return false;
            PaletteOverrides values{};
            for (size_t i = 0; i < values.size(); ++i) {
                const auto edit = form.fields[i].control;
                const auto value = parse_palette_color(control_text(edit));
                if (!value) {
                    if (saving) {
                        MessageBoxW(dialog, L"请输入 #RRGGBB 格式的颜色，或留空使用默认值。", L"配色",
                            MB_OK | MB_ICONWARNING);
                        SetFocus(edit);
                        SendMessageW(edit, EM_SETSEL, 0, -1);
                    }
                    return false;
                }
                values[i] = *value == default_values[i] ? default_color : *value;
            }
            if (values != previewed) {
                apply_chat_theme(theme, values);
                previewed = values;
            }
            if (saving) {
                if (values != original && save_palette_overrides(theme, values, registry_key) != ERROR_SUCCESS) {
                    MessageBoxW(dialog, L"无法保存个人配色。", L"配色", MB_OK | MB_ICONERROR);
                    return false;
                }
                palette_overrides_[theme] = values;
            }
            return true;
        };
        form.alternate = L"恢复默认配色";
        form.accessory = [&](WORD) {
            resetting = true;
            for (size_t i = 0; i < form.fields.size(); ++i) {
                const auto value = format_palette_color(default_values[i]);
                SetWindowTextW(form.fields[i].control, value.c_str());
            }
            resetting = false;
            form.preview(GetParent(form.fields.front().control), false);
        };
        if (form.show(window_, dialog_colors) != IDOK && previewed != original) apply_chat_theme(theme);
    }

    void choose_chat_theme()
    {
        RECT bounds{};
        GetWindowRect(controls_[CODUA_CLASSIC_MENU], &bounds);
        const UINT chosen = show_chat_menu({bounds.left, bounds.bottom}, {
            {1, L"深色", theme_ == CODUA_THEME_DARK}, {2, L"浅色", theme_ == CODUA_THEME_LIGHT},
            {3, L"经典浅色", theme_ == CODUA_THEME_CLASSIC}, {4, L"编辑当前配色…", false}});
        if (!chosen) return;
        if (chosen == 4) {
            edit_chat_palette();
            return;
        }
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
            {1, flags & CODUA_HISTORY_PINNED ? L"取消置顶" : L"置顶", false},
            {2, L"重命名", false}, {3, L"删除", false}}, TPM_RIGHTALIGN);
        if (chosen == 1) chat_request(CODUA_CHAT_PIN);
        else if (chosen == 2) show_rename(true);
        else if (chosen == 3) confirm_history_delete();
    }

    void confirm_history_delete()
    {
        const auto state = codua_chat_get_state(session_.get());
        if (*state.pending_id || !codua_chat_history_flags(history_.get(), state.current_id)) return;
        struct DeleteContext {
            Demo* app;
            std::string id;
        } context{this, state.current_id};
        xui_win32_confirm(window_, L"确定删除此会话？", [](void* data) {
            const auto& request = *static_cast<DeleteContext*>(data);
            auto& app = *request.app;
            const auto current = codua_chat_get_state(app.session_.get());
            if (!*current.pending_id && current.current_id == request.id &&
                codua_chat_history_flags(app.history_.get(), current.current_id)) {
                app.chat_request(CODUA_CHAT_DELETE);
            }
        }, &context);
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
            if (inspector_ == Inspector::logs && action == CODUA_CHAT_SEND) log_refresh_at_ = GetTickCount64() + 250;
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
        if (!streaming && decoded.value.workspace) set_workspace(wide_text(decoded.value.workspace));

        if (streaming) {
            last_stream_ = std::move(bytes);
            InvalidateRect(window_, nullptr, FALSE);
            if (chat_test_ && !test_stream_seen_ && last_stream_.find("模拟流式片段") != std::string::npos) {
                verify_markdown_preview(reply);
                UpdateWindow(window_);
                const auto log = settings_request(settings_port_, settings_route_, {L"logs"});
                verify(log.size() == 6 && log[1] == L"pending" && log[2] == L"2" && log[4] == L"1",
                    "API requests must appear in newest-first order while streaming");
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
        if (inspector_ == Inspector::tools) refresh_inspector();
        if (inspector_ == Inspector::logs) refresh_log_catalog();
        if (state.send == CODUA_CHAT_SEND_DISABLED && std::string_view(reply.resolved_id) == "new" &&
            GetFocus() == window_) {
            SetFocus(controls_[CODUA_EDITOR]);
        }
        if (self_test_) {
            verify_history_preview(reply);
        }
        return true;
    }

    static void verify_markdown_preview(const codua_chat_reply& reply)
    {
        for (size_t i = 0; i + 3 < reply.row_count; ++i) {
            if (std::string_view(reply.rows[i].label) != "模拟流式片段") continue;
            const auto* styles = reply.styles + i;
            verify(styles[0].kind == XUI_TEXT_HEADING && styles[0].heading == 2,
                "The streamed heading must keep its level");
            verify(std::string_view(reply.rows[i + 1].label) == "A 中😀" && styles[1].bold_count == 1 &&
                styles[1].bold[0].start == 2 && styles[1].bold[0].end == 9,
                "Chinese text and emoji must retain the bold byte range");
            verify(styles[3].kind == XUI_TEXT_CODE && std::string_view(styles[3].language) == "lua" &&
                std::string_view(reply.rows[i + 3].label) == "\tlocal 中文 =  1\n\n  return 中文",
                "An unclosed code fence must preserve whitespace in the original code");
            return;
        }
        verify(false, "The transcript must contain the Markdown fixture");
    }

    void verify_transcript_copy(const codua_chat_reply& reply)
    {
        constexpr std::string_view fixture_text = "之前的会话内容";
        size_t row = 0;
        while (row < reply.row_count && std::string_view(reply.rows[row].label).substr(0, fixture_text.size()) != fixture_text) {
            ++row;
        }
        verify(row < reply.row_count, "The copy test needs the fixture transcript");
        xui_rect bounds{};
        verify(xui_get_visible_bounds(ui_.native_handle(), chat_.transcript, &bounds), "Read transcript test viewport");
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
        const auto color = colors_.user_bubble;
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
        const HWND editor = controls_[CODUA_EDITOR];
        SetFocus(editor);
        verify(GetFocus() == editor, "Could not focus the test editor");
        send_pointer(WM_LBUTTONDOWN, {first.x + first.width / 4, first.y + first.height / 2});
        const xui::Point end{last.x + last.width * 0.75f, last.y + last.height / 2};
        send_pointer(WM_MOUSEMOVE, end);
        send_pointer(WM_LBUTTONUP, end);
        verify(GetFocus() == editor && xui_focused_widget(ui_.native_handle()) != chat_.transcript,
            "Selecting transcript text must leave focus in the editor");
        verify_rounded_chat_menu([this] { SendMessageW(window_, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(window_), -1); });
        verify(test_editor_shortcut(XUI_MOD_CONTROL, 'C') && test_copied_text_ == expected,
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

    void verify_workspace()
    {
        // The offline Lua fixture supplies a session rooted outside the executable's working directory.
        verify(workspace_root_ != std::filesystem::current_path() &&
            std::filesystem::is_regular_file(workspace_root_ / L"fixture.json"), "The workspace must follow the session");
        const auto folder = workspace_root_ / L"工作区测试";
        const auto file = folder / L"测试 文件.txt";
        verify(std::filesystem::create_directory(folder), "Could not create the workspace test directory");
        struct Cleanup {
            std::filesystem::path file, folder;
            ~Cleanup() { std::error_code error; std::filesystem::remove(file, error); std::filesystem::remove(folder, error); }
        } cleanup{file, folder};
        inspector_ = Inspector::workspace;
        layout_composer();
        refresh_workspace();
        const auto root = TreeView_GetRoot(inspector_tree_);
        verify(root && workspace_entries_.front().directory && !TreeView_GetChild(inspector_tree_, root),
            "Directories must appear first and load lazily");
        verify(std::ofstream(file).good(), "Could not create the workspace test file");
        activate_inspector_item(root);
        auto child = TreeView_GetChild(inspector_tree_, root);
        verify(child != nullptr, "Expanding must load the directory entries");
        verify(!(GetWindowLongW(inspector_action_, GWL_STYLE) & WS_VISIBLE) && test_editor_shortcut(0, VK_F5),
            "The workspace must refresh via F5 without a toolbar button");
        const auto refreshed_root = TreeView_GetRoot(inspector_tree_);
        child = TreeView_GetChild(inspector_tree_, refreshed_root);
        verify(child && (TreeView_GetItemState(inspector_tree_, refreshed_root, TVIS_EXPANDED) & TVIS_EXPANDED),
            "Refreshing must preserve expanded directories");
        const HWND editor = controls_[CODUA_EDITOR];
        SetWindowTextW(editor, L"查阅");
        TreeView_SelectItem(inspector_tree_, child);
        NMTVKEYDOWN key{};
        key.hdr.hwndFrom = inspector_tree_;
        key.hdr.code = TVN_KEYDOWN;
        key.wVKey = VK_RETURN;
        SendMessageW(window_, WM_NOTIFY, 0, reinterpret_cast<LPARAM>(&key));
        verify(control_text(editor) == L"查阅 @\"工作区测试/测试 文件.txt\" " && GetFocus() == editor,
            "The workspace reference must append to the input and focus it");
        SetFocus(inspector_tree_);
        activate_inspector_item(child, true);
        MSG deferred{};
        verify(PeekMessageW(&deferred, window_, focus_composer_message, focus_composer_message, PM_REMOVE),
            "Mouse activation must defer editor focus until the tree handles the click");
        DispatchMessageW(&deferred);
        verify(GetFocus() == editor, "Clicking a workspace file must return keyboard focus to the editor");
        const auto contents = control_text(editor);
        const auto previous_theme = theme_;
        for (const auto theme : {CODUA_THEME_DARK, CODUA_THEME_LIGHT, CODUA_THEME_CLASSIC}) {
            apply_chat_theme(theme);
            RECT area{}, row{}, label{}, folder{};
            verify(GetClientRect(inspector_tree_, &area) && TreeView_GetItemRect(inspector_tree_, child, &row, FALSE) &&
                TreeView_GetItemRect(inspector_tree_, child, &label, TRUE) &&
                TreeView_GetItemRect(inspector_tree_, refreshed_root, &folder, TRUE),
                "Could not read the inspector row bounds");
            const auto screen = GetDC(inspector_tree_);
            const auto surface = CreateCompatibleDC(screen);
            const auto bitmap = CreateCompatibleBitmap(screen, area.right, area.bottom);
            const auto old = SelectObject(surface, bitmap);
            SendMessageW(inspector_tree_, WM_PRINTCLIENT, reinterpret_cast<WPARAM>(surface), PRF_CLIENT | PRF_ERASEBKGND);
            const auto selected = GetPixel(surface, area.right - 8, (row.top + row.bottom) / 2);
            const auto background = GetPixel(surface, area.right - 8, area.bottom - 8);
            bool has_ink = false, has_color_fringes = false;
            bool has_folder_icon = false, file_has_folder_icon = false;
            const int icon_width = MulDiv(XUI_FOLDER_ICON_WIDTH + 5, GetDpiForWindow(window_), 96);
            const auto has_folder_fill = [&](const RECT& text) {
                for (LONG y = text.top; y < text.bottom; ++y) {
                    for (LONG x = std::max(0L, text.left - icon_width); x < text.left; ++x) {
                        if (GetPixel(surface, x, y) == RGB(244, 184, 72)) return true;
                    }
                }
                return false;
            };
            if (theme == CODUA_THEME_CLASSIC) {
                has_folder_icon = has_folder_fill(folder);
                file_has_folder_icon = has_folder_fill(label);
            }
            if (theme == CODUA_THEME_CLASSIC) {
                for (LONG y = label.top; y < label.bottom; ++y) {
                    for (LONG x = label.left; x < std::min(label.right, area.right); ++x) {
                        const auto pixel = GetPixel(surface, x, y);
                        has_ink |= GetRValue(pixel) < 160;
                        has_color_fringes |= std::abs(GetRValue(pixel) - GetGValue(pixel)) > 4 ||
                            std::abs(GetGValue(pixel) - GetBValue(pixel)) > 4;
                    }
                }
            }
            SelectObject(surface, old);
            DeleteObject(bitmap);
            DeleteDC(surface);
            ReleaseDC(inspector_tree_, screen);
            const auto& colors = *codua_chat_colors(theme);
            verify(background == xui_win32_color(colors.sidebar) && selected == xui_win32_color(colors.theme.tree.selected),
                "The inspector background and selected row must match the history palette");
            if (theme == CODUA_THEME_CLASSIC) {
                verify(has_ink && !has_color_fringes, "Inspector text must render without ClearType color fringes");
                verify(has_folder_icon && !file_has_folder_icon,
                    "The workspace tree must paint the history folder icon on directories only");
            }
        }
        apply_chat_theme(previous_theme);
        SendMessageW(inspector_close_, BM_CLICK, 0, 0);
        verify(inspector_ == Inspector::closed && !(GetWindowLongW(inspector_tree_, GWL_STYLE) & WS_VISIBLE) &&
            !(GetWindowLongW(inspector_close_, GWL_STYLE) & WS_VISIBLE) &&
            control_text(editor) == contents && GetFocus() == editor,
            "Closing the inspector must hide it and leave the draft focused");
        SetWindowTextW(editor, L"");
    }

    void answer_history_delete_for_test(bool accept)
    {
        static constexpr UINT_PTR default_answer = 3;
        const UINT_PTR timer = accept ? 4 : default_answer;
        verify(SetTimer(window_, timer, USER_TIMER_MINIMUM, [](HWND owner, UINT, UINT_PTR id, DWORD) {
            const HWND dialog = GetLastActivePopup(owner);
            if (dialog == owner) return;
            const auto default_button = LOWORD(SendMessageW(dialog, DM_GETDEFID, 0, 0));
            const bool cancel = id == default_answer && default_button == IDCANCEL &&
                GetFocus() == GetDlgItem(dialog, IDCANCEL);
            SendMessageW(dialog, WM_COMMAND, MAKEWPARAM(cancel ? IDCANCEL : IDOK, BN_CLICKED), 0);
        }) != 0, "Could not time the conversation deletion dialog test");
        confirm_history_delete();
        KillTimer(window_, timer);
    }

    void verify_history_preview(const codua_chat_reply& reply)
    {
        if (chat_test_) {
            const auto kind = reply.kind;
            const std::string_view status(reply.status);
            const auto state = codua_chat_get_state(session_.get());
            if (test_chat_stage_ == 0) {
                ++test_chat_stage_;
                const UINT dpi = GetDpiForWindow(window_);
                for (const UINT test_dpi : {96u, 120u, dpi}) {
                    verify(update_controls_font(test_dpi), "Could not update the chat control font");
                    for (const auto control : {CODUA_EDITOR, CODUA_SEARCH, CODUA_MODELS}) {
                        const auto font = reinterpret_cast<HFONT>(SendMessageW(controls_[control], WM_GETFONT, 0, 0));
                        LOGFONTW metrics{};
                        verify(font == controls_font_ && GetObjectW(font, sizeof(metrics), &metrics) == sizeof(metrics) &&
                            metrics.lfHeight == -MulDiv(14, test_dpi, 96) && std::wstring_view(metrics.lfFaceName) == L"Segoe UI",
                            "The native control font must match the current DPI and UI face");
                    }
                    const auto font = GetWindowFont(inspector_tree_);
                    LOGFONTW metrics{};
                    verify(font == inspector_font_ && GetObjectW(font, sizeof(metrics), &metrics) == sizeof(metrics) &&
                        metrics.lfHeight == -MulDiv(14, test_dpi, 96) && metrics.lfQuality == ANTIALIASED_QUALITY,
                        "The inspector font must keep grayscale antialiasing at each DPI");
                }
                layout_composer();
                apply_chat_theme(CODUA_THEME_CLASSIC);
                verify(!welcome_visible_, "The classic layout must display existing conversations");
                verify_rounded_chat_menu([this] { SendMessageW(controls_[CODUA_ACTIONS], BM_CLICK, 0, 0); });
                verify_transcript_copy(reply);
                verify_workspace();
                const auto catalog = settings_request(settings_port_, settings_route_, {L"models", L"2"});
                verify(catalog.size() == 6 && catalog[0] == L"ok" && catalog[1] == L"2" && catalog[4] == L"离线模型",
                    "The settings catalog must retain model order and selection");
                const auto profile = settings_request(settings_port_, settings_route_, {L"model-read", L"2"});
                verify(profile.size() == 11 && profile[3] == L"second" && profile[10] == L"1" &&
                    std::find(profile.begin(), profile.end(), L"offline") == profile.end(),
                    "Model inspection must indicate credential status without returning the token");
                const auto added = settings_request(settings_port_, settings_route_, {L"model-add", L"", L"测试模型",
                    L"http://127.0.0.1/v1", L"fixture", L"openai", L"test-only-key", L"", L"2"});
                verify(added.size() == 8 && added[1] == L"3" && added[6] == L"测试模型", "Could not add a local model");
                const auto edited = settings_request(settings_port_, settings_route_, {L"model-save", added[7], L"改名",
                    L"http://127.0.0.1/v1", L"fixture", L"openai", L"", L"", L"2"});
                verify(edited.size() == 8 && edited[1] == L"2" && edited[6] == L"改名", "Could not edit the local model");
                const auto deleted = settings_request(settings_port_, settings_route_, {L"model-delete", added[7],
                    L"", L"", L"", L"", L"", L"", L"2"});
                verify(deleted == catalog, "Deleting the local model must preserve the active selection");
                const auto tools = settings_request(settings_port_, settings_route_, {L"tools"});
                verify(!tools.empty() && tools[0] == L"ok" &&
                    std::find(tools.begin(), tools.end(), L"Read") != tools.end() &&
                    std::find(tools.begin(), tools.end(), L"fixture_project") != tools.end(),
                    "The tools panel must list built-in tools and project MCP servers");
                const auto project = settings_request(settings_port_, settings_route_, {L"mcp-read", L"fixture_project"});
                verify(project.size() == 7 && project[5] == L"project", "Could not inspect the project server");
                const auto rejected = settings_request(settings_port_, settings_route_, {L"mcp-delete", L"fixture_project"});
                verify(!rejected.empty() && rejected[0] == L"error",
                    "Project MCP configuration must remain workspace-owned");
                const auto mcp = settings_request(settings_port_, settings_route_, {L"mcp-save", L"", L"fixture_user",
                    L"http", project[3], L"[]", L"{\"Authorization\":\"fixture-only\"}", L"2"});
                verify(!mcp.empty() && mcp[0] == L"ok" &&
                    std::find(mcp.begin(), mcp.end(), L"fixture_user") != mcp.end(), "Could not save and reload user MCP");
                const auto user = settings_request(settings_port_, settings_route_, {L"mcp-read", L"fixture_user"});
                verify(user.size() == 7 && user[5] == L"user" && user[6] == L"1", "MCP settings must mask headers");
                const auto settled = [&] {
                    for (int i = 0; i < 25; ++i) {
                        const auto data = settings_request(settings_port_, settings_route_, {L"tools"});
                        if (data.size() > 2 && data[1] == L"ready") return data;
                        Sleep(40);
                    }
                    return SettingsFields{};
                };
                const auto connected = settled();
                verify(std::find(connected.begin(), connected.end(), L"mcp__fixture_project__inspect") != connected.end(),
                    "The tool catalog must show tools discovered over HTTP");
                const auto removed = settings_request(settings_port_, settings_route_, {L"mcp-delete", L"fixture_user"});
                const auto remaining = settled();
                verify(!removed.empty() && removed[0] == L"ok" && !remaining.empty() &&
                    std::find(remaining.begin(), remaining.end(), L"fixture_user") == remaining.end(),
                    "Could not remove the user MCP server");
                for (const auto panel : {Inspector::models, Inspector::tools, Inspector::logs}) {
                    set_inspector(panel);
                    verify((GetWindowLongW(inspector_close_, GWL_STYLE) & WS_VISIBLE) && control_text(inspector_close_) == L"×",
                        "Each inspector panel must show an X close button");
                    const bool show_action = (GetWindowLongW(inspector_action_, GWL_STYLE) & WS_VISIBLE) != 0;
                    verify(show_action == (panel != Inspector::models),
                        "Only the MCP and API panels should show a secondary action");
                    SendMessageW(inspector_close_, BM_CLICK, 0, 0);
                    verify(inspector_ == Inspector::closed && !(GetWindowLongW(inspector_close_, GWL_STYLE) & WS_VISIBLE),
                        "Each inspector panel must close via its button");
                }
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
                verify(std::string_view(state.current_id) == "new" && std::string_view(state.title) == "新对话" &&
                    status == "会话已删除。" && reply.row_count == 0 && welcome_visible_ &&
                    codua_chat_history_session_count(history_.get()) == 0 &&
                    control_text(controls_[CODUA_EDITOR]).empty(), "Delete must replace the conversation with an empty one");
                SetWindowTextW(controls_[CODUA_EDITOR], L"切换前的草稿");
                chat_request(CODUA_CHAT_WORKSPACE, utf8_text((workspace_root_ / L"missing").wstring()).c_str());
                return;
            }
            if (test_chat_stage_ == 7) {
                ++test_chat_stage_;
                verify(status == "无法打开所选目录。" && control_text(controls_[CODUA_EDITOR]) == L"切换前的草稿",
                    "An invalid workspace must preserve the current draft");
                chat_request(CODUA_CHAT_WORKSPACE, utf8_text((workspace_root_ / L"选择 工作区").wstring()).c_str());
                return;
            }
            if (test_chat_stage_ == 8) {
                ++test_chat_stage_;
                verify(kind == CODUA_CHAT_IDLE && std::string_view(state.current_id) == "new" &&
                    status.empty() && reply.row_count == 0 && workspace_root_.filename() == L"选择 工作区" &&
                    control_text(controls_[CODUA_EDITOR]).empty(), "The selected workspace must open a fresh conversation");
                SetWindowTextW(controls_[CODUA_EDITOR], L"新增会话测试");
                SendMessageW(controls_[CODUA_SEND], BM_CLICK, 0, 0);
                verify(codua_chat_get_state(session_.get()).send == CODUA_CHAT_SEND_STOP,
                    "Clicking Send must submit the message");
                return;
            }
            const unsigned flags = codua_chat_history_flags(history_.get(), state.current_id);
            if (test_chat_stage_ == 1) {
                ++test_chat_stage_;
                verify_markdown_preview(reply);
                verify(test_stream_seen_ && kind == CODUA_CHAT_SENT && status.find("已停止") != std::string_view::npos,
                    "The streamed turn did not stop and finish correctly");
                verify(control_text(controls_[CODUA_EDITOR]).empty(), "The streamed turn did not clear the composer");
                const auto detail = settings_request(settings_port_, settings_route_, {L"log-read", L"2"});
                verify(detail.size() == 4 && detail[1].find(L"缓存命中 75%") != std::wstring::npos &&
                    detail[3].size() < 7100, "Request details must include usage and a bounded preview");
                const auto request = settings_request(settings_port_, settings_route_, {L"log-request", L"2"});
                verify(request.size() == 2 && request[1].find(L"Authorization: ***redacted***") != std::wstring::npos &&
                    request[1].find(L"fixture-authorization") == std::wstring::npos &&
                    request[1].find(L"{\"prompt\":\"中文\"}") != std::wstring::npos, "Request copy data must mask credentials");
                const auto response = settings_request(settings_port_, settings_route_, {L"log-response", L"2"});
                verify(response.size() == 2 && response[1].size() == 4000000 + std::wstring_view(L"\n…[原始响应已截断]").size() &&
                    response[1].find(L"data: ") == 0, "Response copy data must retain the capped raw body");
                const SettingsFields empty{L"ok", L"ready"};
                verify(settings_request(settings_port_, settings_route_, {L"log-clear"}) == empty &&
                    settings_request(settings_port_, settings_route_, {L"logs"}) == empty,
                    "Clearing API records must leave an empty log");
                apply_chat_theme(CODUA_THEME_DARK);
                show_rename(true);
                SetWindowTextW(controls_[CODUA_RENAME], L"重命名后的离线会话");
                SendMessageW(window_, WM_COMMAND, MAKEWPARAM(0, BN_CLICKED), reinterpret_cast<LPARAM>(controls_[CODUA_RENAME_SAVE]));
                return;
            }
            if (test_chat_stage_ == 2) {
                ++test_chat_stage_;
                verify_markdown_preview(reply);
                verify(std::string_view(state.title) == "重命名后的离线会话", "Rename did not update the title");
                chat_request(CODUA_CHAT_PIN);
                return;
            }
            if (test_chat_stage_ == 3) {
                ++test_chat_stage_;
                verify(flags & CODUA_HISTORY_PINNED, "Pin did not refresh the history catalog");
                SetWindowTextW(controls_[CODUA_SEARCH], L"missing");
                click({120, CODUA_HISTORY_TOP + 36});
                verify(!*codua_chat_get_state(session_.get()).pending_id, "An unmatched search still had an interactive row");
                SetWindowTextW(controls_[CODUA_SEARCH], L"离线");
                click({120, CODUA_HISTORY_TOP + 36});
                verify(*codua_chat_get_state(session_.get()).pending_id, "Matching conversation could not be opened");
                return;
            }
            if (test_chat_stage_ == 4) {
                ++test_chat_stage_;
                SetWindowTextW(controls_[CODUA_SEARCH], L"");
                SetWindowTextW(controls_[CODUA_EDITOR], L"删除前的草稿");
                answer_history_delete_for_test(false);
                verify(!*codua_chat_get_state(session_.get()).pending_id &&
                    control_text(controls_[CODUA_EDITOR]) == L"删除前的草稿",
                    "Cancel must be the default and preserve the draft without requesting deletion");
                answer_history_delete_for_test(true);
                return;
            }
            if (test_chat_stage_ == 5) {
                ++test_chat_stage_;
                verify(flags & CODUA_HISTORY_PINNED && status == "会话删除失败。" && reply.row_count > 0 &&
                    control_text(controls_[CODUA_EDITOR]) == L"删除前的草稿", "A failed delete must keep the conversation and draft");
                answer_history_delete_for_test(true);
                return;
            }
            verify(kind == CODUA_CHAT_SENT && std::string_view(state.current_id) != "new" &&
                (flags & CODUA_HISTORY_SESSION) && codua_chat_history_session_count(history_.get()) == 1,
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
    INTERNET_PORT settings_port_ = 0;
    std::wstring settings_route_;
    std::unique_ptr<codua_chat_history, decltype(&codua_chat_history_destroy)> history_{
        nullptr, codua_chat_history_destroy};
    codua_chat_view chat_{};
    HWND controls_[CODUA_CONTROL_COUNT]{};
    codua_chat_theme theme_ = CODUA_THEME_DARK;
    codua_chat_palette colors_ = *codua_chat_colors(CODUA_THEME_DARK);
    std::array<PaletteOverrides, CODUA_THEME_COUNT> palette_overrides_{};
    ModelListContext model_list_{};
    bool welcome_visible_ = false;
    bool sidebar_visible_ = true;
    Inspector inspector_ = Inspector::closed;
    SettingsFields model_keys_;
    std::vector<ToolRow> tool_rows_;
    ULONGLONG tools_refresh_at_ = 0;
    SettingsFields log_catalog_, log_ids_;
    ULONGLONG log_refresh_at_ = 0;
    HWND inspector_title_ = nullptr;
    HWND inspector_description_ = nullptr;
    HWND inspector_action_ = nullptr;
    HWND inspector_close_ = nullptr;
    HWND inspector_tree_ = nullptr;
    std::filesystem::path workspace_root_;
    struct WorkspaceEntry {
        std::filesystem::path relative;
        bool directory;
        bool expandable;
        bool loaded = false;
    };
    std::vector<WorkspaceEntry> workspace_entries_;
    std::map<std::filesystem::path, std::set<std::filesystem::path>> workspace_expanded_;
    bool history_collapsed_ = false;
    bool test_rounded_menu_ = false;
    bool rounded_menu_verified_ = false;
    HWND ime_editor_ = nullptr;
    const xui_button_action send_action_{XUI_KEY_ENTER, XUI_MOD_CONTROL, [](void* context) noexcept {
        auto& app = *static_cast<Demo*>(context);
        try {
            app.send_prompt();
        } catch (...) { app.chat_error_ = std::current_exception(); }
    }, this};
    std::unique_ptr<xui_win32_edit_scrollbar, decltype(&xui_win32_edit_scrollbar_destroy)> editor_scrollbar_{
        nullptr, xui_win32_edit_scrollbar_destroy};
    HBRUSH field_brush_ = nullptr;
    HBRUSH search_brush_ = nullptr;
    HFONT controls_font_ = nullptr;
    HFONT inspector_font_ = nullptr;
    HIMAGELIST workspace_images_ = nullptr;
    UINT controls_font_dpi_ = 0;
    std::exception_ptr chat_error_;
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
        verify(args && (history ? (count == 3 || count == 4) && *args.get()[2] : count == (self_test ? 2 : 1)),
            "Invalid xui command line");
        INTERNET_PORT port = 0;
        if (history && count == 4) {
            wchar_t* end = nullptr;
            const auto parsed = std::wcstoul(args.get()[3], &end, 10);
            verify(parsed > 0 && parsed <= 65535 && end && !*end, "Invalid xui settings port");
            port = static_cast<INTERNET_PORT>(parsed);
        }
        Demo app(self_test || history_test, history ? std::filesystem::path(args.get()[2]) : std::filesystem::path{},
            chat_test, port);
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
