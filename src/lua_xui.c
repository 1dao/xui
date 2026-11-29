#define LUA_BUILD_AS_DLL
#include "minilua.h"

#include "layout.h"
#include "win32_input.h"
#include "win32_surface.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char window_type[] = "xui.window";
static const wchar_t window_class[] = L"xui.lua.window";
static SRWLOCK class_lock = SRWLOCK_INIT;

typedef struct queued_event {
    struct queued_event *next;
    xui_layout_event data;
    char strings[];
} queued_event;

typedef struct {
    HWND hwnd;
    HINSTANCE instance;
    xui_ui *ui;
    xui_layout *layout;
    xui_win32_surface *surface;
    xui_win32_input input;
    queued_event *first, *last;
    size_t count;
    HRESULT render_status;
    bool queue_failed;
} lua_window;

static int fail(lua_State *L, const char *message)
{
    lua_pushnil(L);
    lua_pushstring(L, message);
    return 2;
}

static unsigned dispatch_input(void *context, const xui_input_event *event)
{
    lua_window *window = context;
    const unsigned flags = xui_dispatch_input(window->ui, event);
    if (flags & XUI_INPUT_REDRAW) InvalidateRect(window->hwnd, NULL, FALSE);
    return flags;
}

static void resize_layout(lua_window *window)
{
    RECT bounds;
    const UINT dpi = GetDpiForWindow(window->hwnd);
    if (dpi && GetClientRect(window->hwnd, &bounds))
        xui_resize(window->ui, bounds.right * 96.0f / dpi, bounds.bottom * 96.0f / dpi);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message == WM_NCCREATE) {
        const CREATESTRUCTW *create = (const CREATESTRUCTW *)lparam;
        lua_window *window = create->lpCreateParams;
        window->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)window);
    }
    lua_window *window = (lua_window *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!window) return DefWindowProcW(hwnd, message, wparam, lparam);
    LRESULT result;
    if (xui_win32_input_message(&window->input, hwnd, message, wparam, lparam,
        dispatch_input, window, &result)) return result;
    switch (message) {
    case WM_NCDESTROY:
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        window->hwnd = NULL;
        break;
    case WM_SIZE:
        resize_layout(window);
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_DPICHANGED: {
        const RECT *bounds = (const RECT *)lparam;
        SetWindowPos(hwnd, NULL, bounds->left, bounds->top, bounds->right - bounds->left,
            bounds->bottom - bounds->top, SWP_NOZORDER | SWP_NOACTIVATE);
        resize_layout(window);
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint;
        BeginPaint(hwnd, &paint);
        EndPaint(hwnd, &paint);
        if (window->surface && SUCCEEDED(window->render_status))
            window->render_status = xui_win32_surface_draw(window->surface, hwnd, window->ui);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

static void cleanup(lua_window *window)
{
    if (window->hwnd) DestroyWindow(window->hwnd);
    AcquireSRWLockExclusive(&class_lock);
    if (window->instance) UnregisterClassW(window_class, window->instance);
    ReleaseSRWLockExclusive(&class_lock);
    xui_win32_surface_destroy(window->surface);
    xui_layout_free(window->layout);
    xui_destroy(window->ui);
    while (window->first) {
        queued_event *event = window->first;
        window->first = event->next;
        free(event);
    }
    memset(window, 0, sizeof(*window));
}

static HWND create_window(lua_window *window, int width, int height, const wchar_t *title)
{
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        window_class, &window->instance)) return NULL;
    WNDCLASSW info = {0};
    info.hInstance = window->instance;
    info.lpszClassName = window_class;
    info.lpfnWndProc = window_proc;
    info.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    HWND hwnd = NULL;
    AcquireSRWLockExclusive(&class_lock);
    if (RegisterClassW(&info) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
        const DPI_AWARENESS_CONTEXT previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        const UINT dpi = GetDpiForSystem();
        RECT bounds = {0, 0, MulDiv(width, dpi, 96), MulDiv(height, dpi, 96)};
        const DWORD style = WS_OVERLAPPEDWINDOW;
        if (AdjustWindowRectExForDpi(&bounds, style, FALSE, 0, dpi))
            hwnd = CreateWindowExW(0, window_class, title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                bounds.right - bounds.left, bounds.bottom - bounds.top, NULL, NULL, window->instance, window);
        if (previous) SetThreadDpiAwarenessContext(previous);
    }
    ReleaseSRWLockExclusive(&class_lock);
    return hwnd;
}

static const char *c_string(lua_State *L, int index)
{
    size_t length;
    const char *text = luaL_checklstring(L, index, &length);
    luaL_argcheck(L, !memchr(text, '\0', length), index, "embedded NUL");
    return text;
}

static lua_window *get_window(lua_State *L) { return luaL_checkudata(L, 1, window_type); }

static int open_window(lua_State *L)
{
    const lua_Integer width = luaL_checkinteger(L, 1);
    const lua_Integer height = luaL_checkinteger(L, 2);
    const char *title = lua_isnoneornil(L, 3) ? "xui" : c_string(L, 3);
    luaL_argcheck(L, width >= 1 && width <= 16384, 1, "invalid width");
    luaL_argcheck(L, height >= 1 && height <= 16384, 2, "invalid height");
    wchar_t wide_title[4096];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, title, -1, wide_title, _countof(wide_title)))
        return fail(L, "Invalid xui window title");
    lua_window *window = lua_newuserdatauv(L, sizeof(*window), 0);
    memset(window, 0, sizeof(*window));
    luaL_setmetatable(L, window_type);
    window->ui = xui_create((xui_color){20, 27, 39, 255});
    const HWND hwnd = window->ui ? create_window(window, (int)width, (int)height, wide_title) : NULL;
    if (!hwnd || FAILED(xui_win32_surface_create(hwnd, &window->surface))) {
        cleanup(window);
        return fail(L, "Could not initialize the xui window and renderer");
    }
    resize_layout(window);
    SetWindowPos(hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_SHOWWINDOW);
    return 1;
}

static bool accept_event(void *context, xui_action_source source, xui_action_event type, const char *name)
{
    (void)context; (void)type; (void)name;
    return source != XUI_ACTION_C;
}

static void enqueue_event(void *context, const xui_layout_event *data)
{
    lua_window *window = context;
    const size_t name_size = strlen(data->name) + 1;
    const size_t id_size = data->node_id ? strlen(data->node_id) + 1 : 0;
    const size_t label_size = data->node_label ? strlen(data->node_label) + 1 : 0;
    queued_event *event = window->count < 4096 ? malloc(sizeof(*event) + name_size + id_size + label_size) : NULL;
    if (!event) { window->queue_failed = true; return; }
    event->next = NULL;
    event->data = *data;
    event->data.name = memcpy(event->strings, data->name, name_size);
    if (id_size) event->data.node_id = memcpy(event->strings + name_size, data->node_id, id_size);
    if (label_size) event->data.node_label = memcpy(event->strings + name_size + id_size, data->node_label, label_size);
    if (window->last) window->last->next = event;
    else window->first = event;
    window->last = event;
    ++window->count;
}

static int load_layout(lua_State *L)
{
    lua_window *window = get_window(L);
    size_t length;
    const char *json = luaL_checklstring(L, 2, &length);
    if (!window->hwnd) return fail(L, "The xui window is closed");
    if (window->layout) return fail(L, "This window already has a layout");
    const xui_layout_events events = {accept_event, enqueue_event, window};
    xui_layout_error error = {0};
    window->layout = xui_layout_load_events(window->ui, XUI_ROOT, json, length, &events, &error);
    if (!window->layout) return fail(L, error.message[0] ? error.message : "Could not load the xui layout");
    InvalidateRect(window->hwnd, NULL, FALSE);
    lua_pushboolean(L, true);
    return 1;
}

static int set_text(lua_State *L)
{
    lua_window *window = get_window(L);
    const char *id = c_string(L, 2);
    const char *text = c_string(L, 3);
    if (!window->hwnd) return fail(L, "The xui window is closed");
    const bool changed = window->layout && xui_set_text(window->ui, xui_layout_find(window->layout, id), text);
    if (changed) InvalidateRect(window->hwnd, NULL, FALSE);
    lua_pushboolean(L, changed);
    return 1;
}

static int step(lua_State *L)
{
    lua_window *window = get_window(L);
    MSG message;
    for (unsigned i = 0; i < 128 && window->hwnd && PeekMessageW(&message, window->hwnd, 0, 0, PM_REMOVE); ++i) {
        if (message.message == WM_QUIT) {
            PostQuitMessage((int)message.wParam);
            break;
        }
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (window->queue_failed) return fail(L, "Could not enqueue the xui event");
    if (FAILED(window->render_status)) {
        char error[80];
        snprintf(error, sizeof(error), "Could not render xui (0x%08lX)", (unsigned long)window->render_status);
        return fail(L, error);
    }
    lua_pushboolean(L, true);
    return 1;
}

static int poll_event(lua_State *L)
{
    lua_window *window = get_window(L);
    queued_event *event = window->first;
    if (!event) return 0;
    const xui_layout_event *data = &event->data;
    lua_createtable(L, 0, 5);
    lua_pushstring(L, data->type == XUI_ACTION_CLICK ? "click" : "select");
    lua_setfield(L, -2, "type");
    lua_pushinteger(L, (lua_Integer)data->widget);
    lua_setfield(L, -2, "widget");
    lua_pushstring(L, data->name);
    lua_setfield(L, -2, "action");
    if (data->type == XUI_ACTION_SELECT) {
        lua_pushstring(L, data->node_id);
        lua_setfield(L, -2, "node_id");
        lua_pushstring(L, data->node_label);
        lua_setfield(L, -2, "node_label");
    }
    window->first = event->next;
    if (!window->first) window->last = NULL;
    --window->count;
    free(event);
    return 1;
}

static int should_close(lua_State *L)
{
    lua_pushboolean(L, !get_window(L)->hwnd);
    return 1;
}

static int close_window(lua_State *L)
{
    cleanup(get_window(L));
    return 0;
}

__declspec(dllexport) int luaopen_xui(lua_State *L)
{
    static const luaL_Reg methods[] = {
        {"step", step}, {"should_close", should_close}, {"close", close_window},
        {"load_layout", load_layout}, {"set_text", set_text}, {"poll_event", poll_event}, {NULL, NULL},
    };
    static const luaL_Reg module[] = {{"open", open_window}, {NULL, NULL}};
    if (luaL_newmetatable(L, window_type)) {
        lua_pushcfunction(L, close_window);
        lua_setfield(L, -2, "__gc");
        lua_pushcfunction(L, close_window);
        lua_setfield(L, -2, "__close");
        luaL_newlib(L, methods);
        lua_setfield(L, -2, "__index");
    }
    lua_pop(L, 1);
    luaL_newlib(L, module);
    return 1;
}
