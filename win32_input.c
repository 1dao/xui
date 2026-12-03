#include "win32.h"
#include "utils.h"
#include <windowsx.h>
#include <stdlib.h>

struct xui_win32_input {
    bool tracking_mouse;
    wchar_t high_surrogate;
};

xui_win32_input *xui_win32_input_create(void)
{
    return calloc(1, sizeof(xui_win32_input));
}

void xui_win32_input_destroy(xui_win32_input *input)
{
    free(input);
}

static unsigned modifiers(void)
{
    unsigned result = 0;
    if (GetKeyState(VK_SHIFT) < 0) result |= XUI_MOD_SHIFT;
    if (GetKeyState(VK_CONTROL) < 0) result |= XUI_MOD_CONTROL;
    if (GetKeyState(VK_MENU) < 0) result |= XUI_MOD_ALT;
    if (GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0) result |= XUI_MOD_SUPER;
    return result;
}

static xui_point logical_position(HWND window, POINT point)
{
    const UINT dpi = GetDpiForWindow(window);
    const float scale = dpi ? 96.0f / (float)dpi : 1.0f;
    return (xui_point){point.x * scale, point.y * scale};
}

static xui_key key_code(WPARAM key)
{
    if ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) return (xui_key)key;
    if (key >= VK_F1 && key <= VK_F12) return (xui_key)(XUI_KEY_F1 + key - VK_F1);
    switch (key) {
    case VK_TAB: return XUI_KEY_TAB;
    case VK_RETURN: return XUI_KEY_ENTER;
    case VK_ESCAPE: return XUI_KEY_ESCAPE;
    case VK_SPACE: return XUI_KEY_SPACE;
    case VK_BACK: return XUI_KEY_BACKSPACE;
    case VK_DELETE: return XUI_KEY_DELETE;
    case VK_LEFT: return XUI_KEY_LEFT;
    case VK_RIGHT: return XUI_KEY_RIGHT;
    case VK_UP: return XUI_KEY_UP;
    case VK_DOWN: return XUI_KEY_DOWN;
    case VK_HOME: return XUI_KEY_HOME;
    case VK_END: return XUI_KEY_END;
    case VK_PRIOR: return XUI_KEY_PAGE_UP;
    case VK_NEXT: return XUI_KEY_PAGE_DOWN;
    case VK_INSERT: return XUI_KEY_INSERT;
    case VK_SHIFT: return XUI_KEY_SHIFT;
    case VK_CONTROL: return XUI_KEY_CONTROL;
    case VK_MENU: return XUI_KEY_ALT;
    case VK_LWIN: case VK_RWIN: return XUI_KEY_SUPER;
    default: return XUI_KEY_UNKNOWN;
    }
}

bool xui_win32_key_event(UINT message, WPARAM wparam, LPARAM lparam, xui_input_event *event)
{
    const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    if (!down && message != WM_KEYUP && message != WM_SYSKEYUP) return false;
    const xui_key code = key_code(wparam);
    if (code == XUI_KEY_UNKNOWN) return false;
    *event = (xui_input_event){
        .type = down ? XUI_INPUT_KEY_DOWN : XUI_INPUT_KEY_UP,
        .modifiers = modifiers(),
        .data.key = {code, down && (lparam & (1L << 30)) != 0},
    };
    return true;
}

static bool dispatch_text(xui_win32_input *input, UINT message, WPARAM value,
                          xui_win32_input_sink sink, void *context)
{
    wchar_t utf16[2];
    int count = 1;
    const wchar_t high = input->high_surrogate;
    input->high_surrogate = 0;
    if (value < 0x20 || value == 0x7f) return false;
    if (message == WM_CHAR && value >= 0xd800 && value <= 0xdbff) {
        input->high_surrogate = (wchar_t)value;
        return true;
    }
    if (message == WM_CHAR && value >= 0xdc00 && value <= 0xdfff) {
        if (!high) return false;
        utf16[0] = high;
        utf16[1] = (wchar_t)value;
        count = 2;
    } else if (value >= 0x10000 && value <= 0x10ffff && message == WM_UNICHAR) {
        const unsigned codepoint = (unsigned)(value - 0x10000);
        utf16[0] = (wchar_t)(0xd800 + (codepoint >> 10));
        utf16[1] = (wchar_t)(0xdc00 + (codepoint & 0x3ff));
        count = 2;
    } else {
        if (value > 0xffff) return false;
        utf16[0] = (wchar_t)value;
    }
    char utf8[5] = {0};
    size_t bytes;
    if (xui_utf16_to_utf8(utf16, (size_t)count, utf8, sizeof(utf8) - 1, &bytes)) return false;
    const xui_input_event event = {.type = XUI_INPUT_TEXT, .modifiers = modifiers(), .data.text = utf8};
    return (sink(context, &event) & XUI_INPUT_HANDLED) != 0;
}

bool xui_win32_input_message(xui_win32_input *input, HWND window, UINT message, WPARAM wparam, LPARAM lparam,
                             bool preserve_pointer_focus, xui_win32_input_sink sink, void *context, LRESULT *result)
{
    xui_input_event event = {0};
    POINT point = {GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
    *result = 0;
    switch (message) {
    case WM_MOUSEMOVE:
        if (!input->tracking_mouse) {
            TRACKMOUSEEVENT request = {sizeof(request), TME_LEAVE, window, 0};
            input->tracking_mouse = TrackMouseEvent(&request) != FALSE;
        }
        event.type = XUI_INPUT_POINTER_MOVE;
        event.data.pointer.position = logical_position(window, point);
        break;
    case WM_MOUSELEAVE:
        input->tracking_mouse = false;
        event.type = XUI_INPUT_POINTER_LEAVE;
        break;
    case WM_LBUTTONDBLCLK:
        if (!preserve_pointer_focus) SetFocus(window);
        event.type = XUI_INPUT_POINTER_DOUBLE_CLICK;
        event.data.pointer.position = logical_position(window, point);
        event.data.pointer.button = XUI_POINTER_PRIMARY;
        break;
    case WM_LBUTTONDOWN: case WM_LBUTTONUP:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP:
    case WM_XBUTTONDOWN: case WM_XBUTTONUP:
        event.type = (message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN ||
            message == WM_MBUTTONDOWN || message == WM_XBUTTONDOWN) ? XUI_INPUT_POINTER_DOWN : XUI_INPUT_POINTER_UP;
        event.data.pointer.position = logical_position(window, point);
        if (message == WM_RBUTTONDOWN || message == WM_RBUTTONUP) event.data.pointer.button = XUI_POINTER_SECONDARY;
        else if (message == WM_MBUTTONDOWN || message == WM_MBUTTONUP) event.data.pointer.button = XUI_POINTER_MIDDLE;
        else if (message == WM_XBUTTONDOWN || message == WM_XBUTTONUP) {
            event.data.pointer.button = GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? XUI_POINTER_BACK : XUI_POINTER_FORWARD;
        }
        if (!preserve_pointer_focus && event.type == XUI_INPUT_POINTER_DOWN &&
            event.data.pointer.button == XUI_POINTER_PRIMARY) SetFocus(window);
        break;
    case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL: {
        if (!ScreenToClient(window, &point)) return false;
        event.type = XUI_INPUT_SCROLL;
        event.data.scroll.position = logical_position(window, point);
        const float steps = 3.0f * GET_WHEEL_DELTA_WPARAM(wparam) / WHEEL_DELTA;
        if (message == WM_MOUSEHWHEEL) event.data.scroll.x = steps;
        else event.data.scroll.y = -steps;
        break;
    }
    case WM_CANCELMODE: case WM_CAPTURECHANGED:
        event.type = XUI_INPUT_POINTER_CANCEL;
        break;
    case WM_KILLFOCUS:
        input->high_surrogate = 0;
        event.type = XUI_INPUT_FOCUS_LOST;
        break;
    case WM_KEYDOWN: case WM_SYSKEYDOWN: case WM_KEYUP: case WM_SYSKEYUP:
        if (!xui_win32_key_event(message, wparam, lparam, &event)) return false;
        break;
    case WM_UNICHAR: case WM_CHAR:
        if (message == WM_UNICHAR && wparam == UNICODE_NOCHAR) {
            *result = TRUE;
            return true;
        }
        return dispatch_text(input, message, wparam, sink, context);
    default:
        return false;
    }

    event.modifiers = modifiers();
    const unsigned dispatched = sink(context, &event);
    if (dispatched & XUI_INPUT_CAPTURE) {
        SetCapture(window);
        if (GetCapture() != window) {
            event.type = XUI_INPUT_POINTER_CANCEL;
            sink(context, &event);
        }
    }
    if ((message == WM_LBUTTONUP || message == WM_CANCELMODE || message == WM_KILLFOCUS) &&
        GetCapture() == window) ReleaseCapture();
    if (message == WM_XBUTTONDOWN || message == WM_XBUTTONUP) *result = TRUE;
    return (dispatched & XUI_INPUT_HANDLED) != 0 || message == WM_MOUSEMOVE || message == WM_MOUSELEAVE ||
        message == WM_LBUTTONDOWN || message == WM_LBUTTONUP || message == WM_CANCELMODE || message == WM_CAPTURECHANGED;
}

static _Thread_local bool pump_thread_messages;

void xui_win32_enable_thread_message_pump(void)
{
    pump_thread_messages = true;
}

void xui_win32_step_messages(HWND window, HWND popup, xui_win32_message_filter filter, void *context)
{
    MSG message;
    for (unsigned i = 0; i < 128 && IsWindow(window); ++i) {
        /* IME and TSF helper windows can live outside the host window tree. */
        if (pump_thread_messages) {
            if (!PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) break;
        } else if (!PeekMessageW(&message, window, 0, 0, PM_REMOVE) &&
                   !(popup && IsWindow(popup) && PeekMessageW(&message, popup, 0, 0, PM_REMOVE))) {
            break;
        }
        if (message.message == WM_QUIT) {
            PostQuitMessage((int)message.wParam);
            return;
        }
        if (filter && filter(context, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

void xui_win32_splitter_cancel(HWND window, xui_splitter *splitter)
{
    if (!splitter) return;
    xui_splitter_cancel(splitter);
    if (window && GetCapture() == window) ReleaseCapture();
}

bool xui_win32_splitter_message(HWND window, xui_splitter *drag, xui_rect bounds,
    UINT message, WPARAM wparam, LPARAM position, xui_win32_splitter_drag_fn on_drag, void *context)
{
    if (!window || !drag) return false;
    if (drag->dragging) {
        if (message == WM_MOUSEMOVE) {
            const float scale = GetDpiForWindow(window) / 96.0f;
            if (scale && on_drag) on_drag(context,
                (xui_point){GET_X_LPARAM(position) / scale, GET_Y_LPARAM(position) / scale});
            return true;
        }
        if (message == WM_LBUTTONUP || message == WM_CANCELMODE || message == WM_CAPTURECHANGED ||
            message == WM_KILLFOCUS || (message == WM_ACTIVATE && LOWORD(wparam) == WA_INACTIVE)) {
            if (message == WM_CAPTURECHANGED) xui_splitter_cancel(drag);
            else xui_win32_splitter_cancel(window, drag);
            return message == WM_LBUTTONUP || message == WM_CAPTURECHANGED;
        }
    }
    if (message != WM_SETCURSOR && message != WM_LBUTTONDOWN && message != WM_LBUTTONDBLCLK) return false;
    POINT point = {GET_X_LPARAM(position), GET_Y_LPARAM(position)};
    if (message == WM_SETCURSOR) {
        if (LOWORD(position) != HTCLIENT || !GetCursorPos(&point)) return false;
        ScreenToClient(window, &point);
    }
    const float scale = GetDpiForWindow(window) / 96.0f;
    if (!scale) return false;
    const xui_point logical = {point.x / scale, point.y / scale};
    if (!drag->dragging) {
        if (message == WM_SETCURSOR) {
            if (!xui_splitter_hit(bounds, logical)) return false;
        } else {
            if (!xui_splitter_begin(drag, bounds, logical)) return false;
            SetCapture(window);
            if (GetCapture() != window) xui_splitter_cancel(drag);
        }
    }
    SetCursor(LoadCursor(NULL, drag->axis == XUI_SPLIT_Y ? IDC_SIZENS : IDC_SIZEWE));
    return true;
}
