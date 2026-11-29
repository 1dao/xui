#include "win32_form.hpp"
#include "win32_services.h"

#include <dwmapi.h>

#include <algorithm>
#include <climits>

namespace {

struct FormWindow {
    xui::Win32Form& form;
    const xui::Win32FormStyle& style;
    HFONT font = nullptr;
    HBRUSH brush = nullptr;
    bool ready = false;

    ~FormWindow()
    {
        for (auto& field : form.fields) field.control = nullptr;
        if (font) DeleteObject(font);
        if (brush) DeleteObject(brush);
    }

    INT_PTR initialize(HWND window)
    {
        SetWindowTextW(window, form.title);
        const auto background = xui_win32_color(style.background);
        const auto ink = xui_win32_color(style.heading);
        const auto border = xui_win32_color(style.outline);
        DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &background, sizeof(background));
        DwmSetWindowAttribute(window, DWMWA_TEXT_COLOR, &ink, sizeof(ink));
        DwmSetWindowAttribute(window, DWMWA_BORDER_COLOR, &border, sizeof(border));
        const UINT dpi = GetDpiForWindow(window);
        const auto pixel = [dpi](int n) { return MulDiv(n, dpi, 96); };
        font = CreateFontW(-pixel(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        const auto instance = GetModuleHandleW(nullptr);
        const auto native_font = font ? font : GetStockObject(DEFAULT_GUI_FONT);
        const auto add = [&](const wchar_t* kind, const wchar_t* value, DWORD flags, int id,
            int x, int y, int width, int height) {
            const HWND child = CreateWindowExW(0, kind, value, WS_CHILD | WS_VISIBLE | flags,
                pixel(x), pixel(y), pixel(width), pixel(height), window,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
            if (child) SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(native_font), FALSE);
            return child;
        };
        int y = 14, id = 100;
        for (auto& field : form.fields) {
            if (!add(L"STATIC", field.label, SS_CENTERIMAGE, 0, 14, y, 120, 27)) return fail(window);
            const auto value = (field.style & ES_MULTILINE) ? xui_win32_text_crlf(field.value) : field.value;
            const xui_win32_edit_spec spec{field.label, value.c_str(), nullptr, WS_VISIBLE | field.style,
                static_cast<UINT>(id++), (field.style & ES_READONLY) ? 0u : 16384u, &style.edit_frame};
            field.control = xui_win32_edit_create(window, instance,
                {pixel(136), pixel(y), pixel(484), pixel(y + field.height)}, &spec);
            if (!field.control) return fail(window);
            SendMessageW(field.control, WM_SETFONT, reinterpret_cast<WPARAM>(native_font), FALSE);
            y += field.height + 8;
        }
        const DWORD button = WS_TABSTOP | BS_OWNERDRAW;
        if (form.alternate && !add(L"BUTTON", form.alternate, button, IDRETRY, 14, y, 110, 28)) return fail(window);
        if (form.apply && !add(L"BUTTON", form.apply, button, IDYES, 136, y, 120, 28)) return fail(window);
        const bool read_only = std::all_of(form.fields.begin(), form.fields.end(),
            [](const xui::Win32Form::Field& field) { return (field.style & ES_READONLY) != 0; });
        const auto accept = add(L"BUTTON", form.accept, button, IDOK, read_only ? 402 : 310, y, 82, 28);
        if (!accept || (!read_only && !add(L"BUTTON", form.cancel, button, IDCANCEL, 402, y, 82, 28)))
            return fail(window);
        SendMessageW(window, DM_SETDEFID, IDOK, 0);

        RECT bounds{0, 0, pixel(498), pixel(y + 42)}, parent{};
        AdjustWindowRectExForDpi(&bounds, GetWindowLongW(window, GWL_STYLE), FALSE,
            GetWindowLongW(window, GWL_EXSTYLE), dpi);
        if (!GetWindowRect(GetParent(window), &parent))
            SystemParametersInfoW(SPI_GETWORKAREA, 0, &parent, 0);
        const auto width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
        SetWindowPos(window, nullptr, parent.left + (parent.right - parent.left - width) / 2,
            parent.top + (parent.bottom - parent.top - height) / 2, width, height, SWP_NOZORDER);
        ready = true;
        if (read_only) SetFocus(accept);
        return !read_only;
    }

    INT_PTR paint_button(HWND window, const DRAWITEMSTRUCT& item) const
    {
        if (item.CtlType != ODT_BUTTON) return FALSE;
        const auto fill = item.itemState & ODS_SELECTED ? style.button_pressed : style.button;
        const auto border = item.itemState & ODS_FOCUS ? style.focus : style.outline;
        xui_win32_paint_rect(item.hDC, item.rcItem, style.background, style.background);
        xui_win32_paint_rounded_rect(item.hDC, item.rcItem, MulDiv(8, GetDpiForWindow(window), 96), fill, border);
        std::wstring label(static_cast<size_t>(GetWindowTextLengthW(item.hwndItem)) + 1, L'\0');
        const int length = GetWindowTextW(item.hwndItem, label.data(), static_cast<int>(label.size()));
        xui_win32_paint_control_text(item.hDC, item.hwndItem, item.rcItem, label.data(), length, style.heading, DT_CENTER);
        return TRUE;
    }

    INT_PTR command(HWND window, WPARAM wparam)
    {
        if (!ready) return FALSE;
        if (HIWORD(wparam) == EN_CHANGE && form.preview) {
            try { form.preview(window, false); }
            catch (...) { MessageBeep(MB_ICONWARNING); }
            return TRUE;
        }
        const WORD id = LOWORD(wparam);
        if (id != IDOK && id != IDCANCEL && id != IDRETRY && id != IDYES) return FALSE;
        if (form.accessory && (id == IDRETRY || id == IDYES)) {
            try { form.accessory(id); }
            catch (...) { MessageBeep(MB_ICONWARNING); }
            return TRUE;
        }
        if (id == IDOK) {
            if (form.preview) {
                if (!form.preview(window, true)) return TRUE;
            } else {
                for (auto& field : form.fields) {
                    if (field.style & ES_READONLY) continue;
                    const int length = GetWindowTextLengthW(field.control);
                    field.value.resize(static_cast<size_t>(length) + 1);
                    field.value.resize(GetWindowTextW(field.control, field.value.data(), length + 1));
                }
            }
        }
        EndDialog(window, id);
        return TRUE;
    }

    static INT_PTR fail(HWND window)
    {
        EndDialog(window, -1);
        return TRUE;
    }

    static INT_PTR CALLBACK message(HWND window, UINT code, WPARAM wparam, LPARAM lparam)
    {
        try {
            if (code == WM_INITDIALOG) {
                auto& state = *reinterpret_cast<FormWindow*>(lparam);
                SetWindowLongPtrW(window, DWLP_USER, lparam);
                return state.initialize(window);
            }
            if (code == WM_CLOSE) {
                EndDialog(window, IDCANCEL);
                return TRUE;
            }
            auto* state = reinterpret_cast<FormWindow*>(GetWindowLongPtrW(window, DWLP_USER));
            if (!state) return FALSE;
            if (code == WM_CTLCOLORDLG || code == WM_CTLCOLOREDIT || code == WM_CTLCOLORSTATIC) {
                const auto dc = reinterpret_cast<HDC>(wparam);
                SetBkColor(dc, xui_win32_color(state->style.background));
                SetTextColor(dc, xui_win32_color(state->style.text));
                return reinterpret_cast<INT_PTR>(state->brush);
            }
            if (code == WM_DRAWITEM)
                return state->paint_button(window, *reinterpret_cast<const DRAWITEMSTRUCT*>(lparam));
            if (code == WM_COMMAND) return state->command(window, wparam);
            return FALSE;
        } catch (...) {
            return fail(window);
        }
    }
};

}

INT_PTR xui::Win32Form::show(HWND parent, const Win32FormStyle& style)
{
    int height = 54;
    for (const auto& field : fields) {
        if (!field.label || !*field.label || field.height <= 0 || field.height > SHRT_MAX - height - 8)
            return -1;
        height += field.height + 8;
    }
    FormWindow state{*this, style};
    state.brush = CreateSolidBrush(xui_win32_color(style.background));
    if (!state.brush) return -1;
    struct alignas(DWORD) {
        DLGTEMPLATE dialog;
        WORD menu, window_class, title;
    } layout{};
    layout.dialog.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME;
    layout.dialog.cx = 315;
    layout.dialog.cy = static_cast<short>(height / 2 + 10);
    return DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.dialog, parent, FormWindow::message,
        reinterpret_cast<LPARAM>(&state));
}
