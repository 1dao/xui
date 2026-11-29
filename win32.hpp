#pragma once

#include "win32.h"

#include <cstdlib>
#include <functional>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <vector>

/* Read the current text of a native control. Empty controls return an empty string. */
inline std::wstring xui_win32_control_text(HWND control)
{
    const std::unique_ptr<wchar_t, decltype(&std::free)> text(xui_win32_read_control_text(control), std::free);
    if (!text) throw std::bad_alloc();
    return std::wstring(text.get());
}

/* For native multiline edits and clipboard text. Existing CRLF is preserved. */
inline std::wstring xui_win32_text_crlf(std::wstring_view text)
{
    size_t length;
    const std::unique_ptr<wchar_t, decltype(&std::free)> converted(
        xui_win32_copy_crlf(text.data(), text.size(), &length), std::free);
    if (!converted) throw std::bad_alloc();
    return std::wstring(converted.get(), length);
}

namespace xui {

using Win32FormStyle = xui_win32_form_style;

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


inline INT_PTR Win32Form::show(HWND parent, const Win32FormStyle& style)
{
    struct Adapter {
        Win32Form& source;
        std::vector<xui_win32_form_field> native;

        ~Adapter()
        {
            for (size_t i = 0; i < native.size(); ++i) std::free(native[i].result);
            for (auto& field : source.fields) field.control = nullptr;
        }

        void sync_controls()
        {
            for (size_t i = 0; i < native.size(); ++i) source.fields[i].control = native[i].control;
        }

        static bool on_preview(void* context, HWND window, bool saving)
        {
            auto& adapter = *static_cast<Adapter*>(context);
            adapter.sync_controls();
            try { return adapter.source.preview(window, saving); }
            catch (...) {
                if (saving) EndDialog(window, -1);
                else MessageBeep(MB_ICONWARNING);
                return false;
            }
        }

        static void on_accessory(void* context, WORD id)
        {
            auto& adapter = *static_cast<Adapter*>(context);
            adapter.sync_controls();
            try { adapter.source.accessory(id); }
            catch (...) { MessageBeep(MB_ICONWARNING); }
        }
    };

    try {
        Adapter adapter{*this, std::vector<xui_win32_form_field>(fields.size())};
        for (size_t i = 0; i < fields.size(); ++i) {
            const auto& field = fields[i];
            adapter.native[i] = {field.label, field.value.c_str(), field.style, field.height, nullptr, nullptr};
        }
        const xui_win32_form form{title, adapter.native.data(), adapter.native.size(), accept, cancel, alternate, apply,
            accessory ? Adapter::on_accessory : nullptr, preview ? Adapter::on_preview : nullptr, &adapter};
        const INT_PTR result = xui_win32_form_show(parent, &form, &style);
        if (result == IDOK) {
            for (size_t i = 0; i < fields.size(); ++i) {
                if (adapter.native[i].result) fields[i].value = adapter.native[i].result;
            }
        }
        return result;
    } catch (...) {
        return -1;
    }
}

}
