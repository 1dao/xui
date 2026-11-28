#ifndef XUI_WIN32_SERVICES_H
#define XUI_WIN32_SERVICES_H

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Select one filesystem item on the UI thread. Title and initial directory
 * are optional. S_OK returns a path owned by the caller (CoTaskMemFree).
 * S_FALSE means cancel. Errors return a failing HRESULT. */
HRESULT xui_win32_pick_path(HWND owner, const wchar_t *title, const wchar_t *initial_directory,
                           bool directory, wchar_t **path);

/* Write NUL-terminated UTF-16 as CF_UNICODETEXT, normalizing LF to CRLF. */
bool xui_win32_write_clipboard(HWND owner, const wchar_t *text);

#ifdef __cplusplus
}

#include <string>
#include <string_view>

/* For native multiline edits and clipboard text. Existing CRLF is preserved. */
std::wstring xui_win32_text_crlf(std::wstring_view text);
#endif

#endif
