#ifndef XUI_WIN32_INPUT_H
#define XUI_WIN32_INPUT_H

#include "ui.h"
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool tracking_mouse;
    /* A read-only hit target may keep the current native keyboard focus. */
    bool preserve_pointer_focus;
    wchar_t high_surrogate;
} xui_win32_input;

typedef unsigned (*xui_win32_input_sink)(void *context, const xui_input_event *event);

/* Decode a key message before TranslateMessage. IME-owned VK_PROCESSKEY
 * messages have no xui key and stay in the normal Win32 message path. */
bool xui_win32_key_event(UINT message, WPARAM wparam, LPARAM lparam, xui_input_event *event);

/* Call from the host window procedure. Native text controls keep their own
 * messages. A false result lets the host handle the original message. */
bool xui_win32_input_message(xui_win32_input *input, HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                             xui_win32_input_sink sink, void *context, LRESULT *result);

typedef bool (*xui_win32_message_filter)(void *context, const MSG *message);
/* Dispatch a bounded batch for the window, its children, and an optional native popup
 * on the owning thread. Owned top-level popups are not children of the window. */
void xui_win32_step_messages(HWND window, HWND popup, xui_win32_message_filter filter, void *context);

#ifdef __cplusplus
}
#endif
#endif
