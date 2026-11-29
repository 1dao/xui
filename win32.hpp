#pragma once

#include "win32.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

/* Read the current text of a native control. Empty controls return an empty string. */
std::wstring xui_win32_control_text(HWND control);

/* For native multiline edits and clipboard text. Existing CRLF is preserved. */
std::wstring xui_win32_text_crlf(std::wstring_view text);

namespace xui {

struct Win32FormStyle {
    xui_color background, text, heading, outline;
    xui_color button, button_pressed, focus;
    xui_win32_edit_frame edit_frame;
};

struct Win32Form {
    struct Field {
        const wchar_t* label; // Nonempty and unique within the form.
        std::wstring value;
        DWORD style = ES_AUTOHSCROLL;
        int height = 27; // Logical pixels at 96 DPI.
        HWND control = nullptr; // Borrowed during callbacks.
    };

    const wchar_t* title;
    std::vector<Field> fields;
    const wchar_t* accept = L"OK";
    const wchar_t* cancel = L"Cancel";
    const wchar_t* alternate = nullptr; // IDRETRY
    const wchar_t* apply = nullptr; // IDYES
    std::function<void(WORD)> accessory{}; // Handle an alternate/apply click without closing.
    // Called after edits and on OK. Returning false on OK keeps the form open.
    // With a callback, the caller reads and handles values through Field::control.
    std::function<bool(HWND, bool saving)> preview{};

    // Runs modally on the UI thread. Keep the field list and labels valid
    // until return. On OK without preview, editable field values are updated.
    // Returns the closing button ID or -1 on failure.
    INT_PTR show(HWND parent, const Win32FormStyle& style);
};

}
