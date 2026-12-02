#define COBJMACROS
#include "win32_host.h"
#include "layout.h"
#include "win32.h"
#include "win32_workspace.h"
#include "utils.h"

#include <shellapi.h>
#include <windowsx.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static const wchar_t window_class[] = L"xui.demo";

static bool demo_window_message(void *context, UINT message, WPARAM wparam, LPARAM lparam,
    LRESULT *result, xui_chat_error *error);
static bool demo_shortcut_message(void *context, const MSG *message, bool *handled, xui_chat_error *error);

static void set_error(xui_chat_error *error, const char *message)
{
    if (error) snprintf(error->message, sizeof(error->message), "%s", message);
}

static bool check_graphics(HRESULT status, const char *operation, xui_chat_error *error)
{
    if (SUCCEEDED(status)) return true;
    if (error) snprintf(error->message, sizeof(error->message), "%s failed (0x%08lX)", operation, (unsigned long)status);
    return false;
}

static void fail_host(xui_win32_host *host, const xui_chat_error *error)
{
    if (host->failed) return;
    host->failed = true;
    host->error = *error;
    if (host->embedded) return;
    fprintf(stderr, "%s\n", error->message);
    if (!host->history && !host->self_test) {
        MessageBoxA(host->window, error->message, "xui", MB_OK | MB_ICONERROR);
    }
    PostQuitMessage(1);
}

static LRESULT CALLBACK host_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    xui_win32_host *host;
    if (message == WM_NCCREATE) {
        const CREATESTRUCTW *creation = (const CREATESTRUCTW *)lparam;
        host = creation->lpCreateParams;
        host->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)host);
    } else {
        host = (xui_win32_host *)GetWindowLongPtrW(window, GWLP_USERDATA);
    }
    if (!host) return DefWindowProcW(window, message, wparam, lparam);
    xui_chat_error error = {0};
    LRESULT result = 0;
    if (!host->dispatch(host->context, message, wparam, lparam, &result, &error)) {
        fail_host(host, &error);
    }
    if (message == WM_NCDESTROY) {
        host->window = NULL;
        SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    }
    return result;
}

void *xui_win32_host_context(HWND window)
{
    const xui_win32_host *host = (const xui_win32_host *)GetWindowLongPtrW(window, GWLP_USERDATA);
    return host ? host->context : NULL;
}

bool xui_win32_host_open(xui_win32_host *host, HINSTANCE instance, xui_chat_error *error)
{
    WNDCLASSW window_info = {.style = CS_DBLCLKS, .lpfnWndProc = host_window_proc, .hInstance = instance,
        .hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)), .lpszClassName = window_class};
    if (!RegisterClassW(&window_info) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        set_error(error, "RegisterClassW failed");
        return false;
    }
    host->instance = instance;
    DWORD style = WS_OVERLAPPEDWINDOW | (host->history ? WS_CLIPCHILDREN : 0);
    const UINT dpi = GetDpiForSystem();
    RECT size = {0, 0, MulDiv(host->history ? 1200 : 672, dpi, 96),
        MulDiv(host->history ? 876 : 304, dpi, 96)};
    if (host->history) {
        RECT work;
        if (SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
            if (size.right > work.right - work.left) size.right = work.right - work.left;
            if (size.bottom > work.bottom - work.top) size.bottom = work.bottom - work.top;
        }
    } else if (!AdjustWindowRectExForDpi(&size, style, FALSE, 0, dpi)) {
        set_error(error, "AdjustWindowRectExForDpi failed");
        return false;
    }
    HWND window = CreateWindowExW(0, window_class, host->history ? L"Codua 历史会话" : L"xui", style,
        CW_USEDEFAULT, CW_USEDEFAULT, size.right - size.left, size.bottom - size.top, NULL, NULL, instance, host);
    if (host->failed) {
        if (error) *error = host->error;
        return false;
    }
    if (window) return true;
    set_error(error, "CreateWindowExW failed");
    return false;
}

bool xui_win32_host_open_graphics(xui_win32_host *host, xui_chat_error *error)
{
    ID3D11Device *device;
    ID3D11DeviceContext *context;
    IDXGIDevice *dxgi;
    HRESULT status = xui_d3d11_create_window_swap_chain(host->window, host->history, &device, &context, &dxgi,
        &host->swap_chain);
    if (!check_graphics(status, "Create D3D11 window surface", error)) return false;
    status = xui_d3d11_create(dxgi, &host->renderer);
    IDXGIDevice_Release(dxgi);
    ID3D11DeviceContext_Release(context);
    ID3D11Device_Release(device);
    if (!check_graphics(status, "Initialize Direct2D and DirectWrite", error)) return false;
    return !host->history || check_graphics(xui_d3d11_set_han_fallback(host->renderer, L"Noto Sans SC"),
        "Set the chat's Chinese font fallback", error);
}

void xui_win32_host_close(xui_win32_host *host)
{
    if (host->window) DestroyWindow(host->window);
    if (host->instance) {
        UnregisterClassW(window_class, host->instance);
        host->instance = NULL;
    }
    xui_d3d11_destroy(host->renderer);
    host->renderer = NULL;
    if (host->swap_chain) {
        IDXGISwapChain1_Release(host->swap_chain);
        host->swap_chain = NULL;
    }
    xui_win32_host_set_request(host, NULL, 0);
}

HRESULT xui_win32_host_present(xui_win32_host *host, UINT interval)
{
    return IDXGISwapChain1_Present(host->swap_chain, interval, 0);
}

HRESULT xui_win32_host_describe_swap_chain(const xui_win32_host *host, DXGI_SWAP_CHAIN_DESC1 *description)
{
    return IDXGISwapChain1_GetDesc1(host->swap_chain, description);
}

bool xui_win32_host_verify_swap_retry(xui_win32_host *host, xui_chat_error *error)
{
    xui_d3d11_viewport viewport;
    if (!xui_d3d11_window_viewport(host->window, &viewport)) {
        set_error(error, "Read the test window viewport");
        return false;
    }
    xui_d3d11_renderer *renderer = host->renderer;
    IDXGISwapChain *chain = (IDXGISwapChain *)host->swap_chain;
    const UINT width = viewport.pixel_width, height = viewport.pixel_height;
    IDXGISurface *held = NULL;
    if (!check_graphics(IDXGISwapChain_GetBuffer(chain, 0, &IID_IDXGISurface, (void **)&held),
            "Hold a reference to the back buffer", error)) return false;
    const char *failure = NULL;
    if (xui_d3d11_prepare_swap_target(renderer, chain, width, height, viewport.dpi + 24) != S_OK ||
        xui_d3d11_prepare_swap_target(renderer, chain, width, height, viewport.dpi + 24) != S_FALSE) {
        failure = "DPI changes should rebind the same buffer and cache the new DPI";
    } else if (SUCCEEDED(xui_d3d11_prepare_swap_target(renderer, chain, width + 8, height + 8, viewport.dpi))) {
        failure = "Holding a back buffer should block resize";
    }
    IDXGISurface_Release(held);
    if (failure) {
        set_error(error, failure);
        return false;
    }
    return check_graphics(xui_d3d11_prepare_swap_target(renderer, chain, width + 8, height + 8, viewport.dpi),
        "Retry a swap chain resize after releasing the back buffer", error);
}

void xui_win32_host_set_request(xui_win32_host *host, char *request, size_t size)
{
    free(host->pending_request);
    host->pending_request = request;
    host->pending_request_size = size;
}

static bool host_shortcut(void *context, const MSG *message)
{
    xui_win32_host *host = context;
    if (host->failed) return false;
    bool handled = false;
    xui_chat_error error = {0};
    if (host->shortcut(host->context, message, &handled, &error)) return handled;
    fail_host(host, &error);
    return true;
}

bool xui_win32_host_step(xui_win32_host *host, HWND popup, xui_chat_error *error)
{
    if (!host->failed) xui_win32_step_messages(host->window, popup, host_shortcut, host);
    if (!host->failed) return true;
    if (error) *error = host->error;
    return false;
}

bool xui_win32_host_run(xui_win32_host *host, int show, int *result, xui_chat_error *error)
{
    ShowWindow(host->window, show);
    MSG message = {0};
    BOOL status;
    while ((status = GetMessageW(&message, NULL, 0, 0)) > 0) {
        if (host_shortcut(host, &message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (status == -1) {
        set_error(error, "GetMessageW failed");
        return false;
    }
    *result = host->failed ? 1 : (int)message.wParam;
    return true;
}

static DPI_AWARENESS_CONTEXT enter_dpi_context(void)
{
    return SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

static void leave_dpi_context(DPI_AWARENESS_CONTEXT previous)
{
    if (previous) SetThreadDpiAwarenessContext(previous);
}

bool xui_win32_demo_state_init(xui_win32_demo_state *state, const xui_win32_demo_config *config,
    xui_color background)
{
    state->self_test = config->self_test;
    state->conversation_test = config->conversation_test;
    state->embedded = config->embedded;
    state->paths = config->paths;
    state->settings_port = config->settings_port;
    state->settings = config->settings;
    state->settings_context = config->settings_context;
    state->sidebar_visible = true;
    state->host.context = state;
    state->host.dispatch = demo_window_message;
    state->host.shortcut = demo_shortcut_message;
    state->controls.colors = *codua_chat_colors(CODUA_THEME_DARK);
    state->ui = xui_create(background);
    if (!state->ui) return false;
    state->input = xui_win32_input_create();
    return state->input != NULL;
}

void xui_win32_demo_state_dispose(xui_win32_demo_state *state)
{
    xui_win32_host_close(&state->host);
    xui_win32_chat_controls_dispose(&state->controls);
    if (state->wrap_published) DeleteFileW(state->paths->wrap);
    free(state->last_stream);
    free(state->selected_node);
    free(state->test_copied_text);
    if (state->session) codua_chat_session_destroy(state->session);
    if (state->ui) xui_destroy(state->ui);
    if (state->input) xui_win32_input_destroy(state->input);
    if (state->workspace) xui_win32_workspace_destroy(state->workspace);
    free(state->workspace_root);
    if (state->settings_inspector) xui_win32_inspector_destroy(state->settings_inspector);
    if (state->history) codua_chat_history_destroy(state->history);
}

bool xui_win32_demo_set_selected_node(xui_win32_demo_state *state, const char *id)
{
    char *copy = xui_copy_string(id);
    if (!copy) {
        state->widget_failed = true;
        return false;
    }
    free(state->selected_node);
    state->selected_node = copy;
    return true;
}

static void demo_count_click(void *context)
{
    xui_win32_demo_state *state = context;
    char text[48];
    snprintf(text, sizeof(text), "点击次数  %d", ++state->clicks);
    if (!xui_set_text(state->ui, state->counter, text)) state->widget_failed = true;
}

static void demo_select_node(void *context, const char *id, const char *label)
{
    xui_win32_demo_state *state = context;
    if (!xui_win32_demo_set_selected_node(state, id)) return;
    ++state->selections;
    static const char prefix[] = "已选  ";
    const size_t length = strlen(label);
    char *text = length <= SIZE_MAX - sizeof(prefix) ? malloc(sizeof(prefix) + length) : NULL;
    if (!text) {
        state->widget_failed = true;
        return;
    }
    memcpy(text, prefix, sizeof(prefix) - 1);
    memcpy(text + sizeof(prefix) - 1, label, length + 1);
    if (!xui_set_text(state->ui, state->selection, text)) state->widget_failed = true;
    free(text);
}

bool xui_win32_demo_configure_widgets(xui_win32_demo_state *state)
{
    xui_ui *ui = state->ui;
    const xui_color panel_color = {34, 45, 61, 255};
    const xui_color foreground = {239, 246, 255, 255}, secondary = {169, 188, 211, 255};
    xui_widget_id panel = xui_add_panel(ui, XUI_ROOT, (xui_rect){24, 24, 272, 182}, panel_color);
    if (panel == XUI_INVALID_WIDGET ||
        xui_add_label(ui, panel, (xui_rect){20, 14, 232, 36}, "xui 控件演示", 27, foreground) == XUI_INVALID_WIDGET) {
        return false;
    }
    state->counter = xui_add_label(ui, panel, (xui_rect){20, 60, 232, 27}, "点击次数  0", 17, secondary);
    const xui_button_style button_style = xui_default_button_style();
    if (state->counter == XUI_INVALID_WIDGET ||
        xui_add_button(ui, panel, (xui_rect){20, 108, 144, 42}, "增加一次", demo_count_click, state,
            &button_style) == XUI_INVALID_WIDGET) return false;

    xui_widget_id history = xui_add_panel(ui, XUI_ROOT, (xui_rect){316, 24, 332, 256}, panel_color);
    if (history == XUI_INVALID_WIDGET ||
        xui_add_label(ui, history, (xui_rect){16, 8, 300, 32}, "历史会话", 20, foreground) == XUI_INVALID_WIDGET) {
        return false;
    }
    state->selection = xui_add_label(ui, XUI_ROOT, (xui_rect){24, 225, 272, 32},
        "请选择一个节点", 16, secondary);
    if (state->selection == XUI_INVALID_WIDGET) return false;
    const xui_tree_node nodes[] = {
        {"work", "工作区", 0, true},
        {"planning", "项目计划", 1, false},
        {"requirements", "需求整理", 2, false},
        {"review", "方案评审", 2, false},
        {"debug", "调试记录", 1, false},
        {"theme", "配色调整", 1, false},
        {"release", "发布检查", 1, false},
        {"feature", "功能迭代", 1, false},
        {"notes", "会议纪要", 1, false},
        {"search", "搜索索引", 1, false},
        {"tests", "测试记录", 1, false},
        {"archive", "归档会话", 1, false},
        {"personal", "个人项目", 0, false},
        {"journal", "开发日志", 1, false},
        {"reading", "阅读笔记", 1, false},
    };
    const xui_tree_style tree_style = xui_default_tree_style();
    return xui_add_tree(ui, history, (xui_rect){16, 48, 300, 192}, nodes, sizeof(nodes) / sizeof(*nodes),
        demo_select_node, state, &tree_style) != XUI_INVALID_WIDGET;
}

bool xui_win32_demo_replace_history(xui_win32_demo_state *state, const codua_chat_catalog *catalog)
{
    codua_chat_history *updated = codua_chat_history_create(catalog);
    if (!updated) return false;
    codua_chat_history_destroy(state->history);
    state->history = updated;
    return true;
}

static bool demo_send_request(void *context, const char *id, const char *action, unsigned profile, const char *text)
{
    xui_win32_demo_state *state = context;
    char *request = codua_chat_encode_request(id, action, profile, text);
    if (!request) return false;
    const size_t size = strlen(request);
    if (state->embedded) {
        xui_win32_host_set_request(&state->host, request, size);
        state->host.cancel_requested = false;
        return true;
    }
    DeleteFileW(state->paths->cancel);
    const bool written = xui_write_file_atomic(state->paths->selection, request, size);
    free(request);
    return written;
}

static bool demo_cancel_request(void *context)
{
    xui_win32_demo_state *state = context;
    if (state->embedded) {
        state->host.cancel_requested = true;
        return true;
    }
    return xui_write_file_atomic(state->paths->cancel, NULL, 0);
}

static bool allow_chat_action(void *context, xui_action_source source, xui_action_event type, const char *name)
{
    (void)context;
    return source != XUI_ACTION_LUA &&
        ((type == XUI_ACTION_SELECT && strcmp(name, "chat.history.open") == 0) ||
         (type == XUI_ACTION_CLICK && strcmp(name, "chat.workspace.pick") == 0));
}

static void perform_chat_action(void *context, const xui_layout_event *event)
{
    xui_win32_demo_state *state = context;
    if (event->type == XUI_ACTION_CLICK) {
        PostMessageW(state->host.window, XUI_WIN32_PICK_WORKSPACE, 0, 0);
    } else if (strncmp(event->node_id, "s:", 2) == 0 && !state->input_failed &&
        !xui_win32_demo_request_chat(state, CODUA_CHAT_OPEN, event->node_id + 2, &state->input_error)) {
        state->input_failed = true;
    }
}

bool xui_win32_demo_configure_chat(xui_win32_demo_state *state, const xui_win32_demo_config *config,
    xui_chat_error *error)
{
    codua_chat_packet *decoded = NULL;
    if (codua_chat_decode_catalog(config->catalog, config->catalog_size, &decoded) != CODUA_CHAT_PACKET_OK) {
        set_error(error, "Invalid Codua history");
        return false;
    }
    bool loaded = xui_win32_demo_replace_history(state, codua_chat_packet_catalog(decoded));
    codua_chat_packet_dispose(&decoded);
    if (!loaded) {
        set_error(error, "Could not allocate Codua history");
        return false;
    }
    xui_layout_error layout_error = {0};
    const xui_layout_events events = {allow_chat_action, perform_chat_action, state};
    if (!codua_chat_build(&state->view, state->ui, &events, config->layout, config->layout_size, &layout_error)) {
        if (!layout_error.message[0]) {
            set_error(error, "Could not build shared chat controls from chat.layout.json");
        } else if (error && layout_error.offset != SIZE_MAX) {
            snprintf(error->message, sizeof(error->message), "chat.layout.json at byte %zu: %s",
                layout_error.offset, layout_error.message);
        } else if (error) {
            snprintf(error->message, sizeof(error->message), "chat.layout.json: %s", layout_error.message);
        }
        return false;
    }
    const codua_chat_transport transport = {state, demo_send_request, demo_cancel_request};
    state->session = codua_chat_session_create(state->ui, &state->view, transport);
    if (state->session) return true;
    set_error(error, "Could not create shared chat session");
    return false;
}

static bool welcome_visible(const xui_win32_demo_state *state)
{
    const codua_chat_state chat = codua_chat_get_state(state->session);
    return !chat.has_transcript && !*chat.pending_id && chat.send == CODUA_CHAT_SEND_READY &&
        strcmp(chat.current_id, "new") == 0;
}

void xui_win32_demo_layout(xui_win32_demo_state *state, float width, float height, UINT dpi)
{
    xui_rect panel = {0};
    const bool inspector = state->inspector != XUI_INSPECTOR_CLOSED;
    if (inspector) xui_get_bounds(state->ui, state->view.inspector, &panel);
    const bool sidebar = state->sidebar_visible && (!inspector || width - panel.width >= 800.0f);
    state->welcome_visible = welcome_visible(state);
    const bool was_dragging = state->view.history_splitter.dragging;
    codua_chat_layout(&state->view, state->ui, width, height, state->welcome_visible, sidebar, inspector);
    if (was_dragging && !state->view.history_splitter.dragging) {
        xui_win32_splitter_cancel(state->host.window, &state->view.history_splitter);
    }
    xui_win32_chat_controls_layout(&state->controls, state->ui, &state->view, dpi, state->inspector);
}

void xui_win32_demo_layout_window(xui_win32_demo_state *state)
{
    RECT client = {0};
    GetClientRect(state->host.window, &client);
    const UINT dpi = GetDpiForWindow(state->host.window);
    if (dpi) xui_win32_demo_layout(state, client.right * 96.0f / dpi, client.bottom * 96.0f / dpi, dpi);
}

unsigned xui_win32_demo_selected_profile(const xui_win32_demo_state *state)
{
    return (unsigned)(SendMessageW(state->controls.items[CODUA_MODELS], CB_GETCURSEL, 0, 0) + 1);
}

bool xui_win32_demo_sync_chat(xui_win32_demo_state *state)
{
    const codua_chat_state chat = codua_chat_get_state(state->session);
    const HWND *items = state->controls.items;
    const bool ready = chat.send == CODUA_CHAT_SEND_READY;
    const bool can_stop = chat.send == CODUA_CHAT_SEND_STOP;
    SetWindowTextW(items[CODUA_SEND], can_stop || chat.send == CODUA_CHAT_SEND_STOPPING ? L"■" : L"⬆");
    if (!xui_set_text(state->ui, state->view.readiness, ready ? "ready" : "busy")) return false;
    EnableWindow(items[CODUA_SEND], ready || can_stop);
    EnableWindow(items[CODUA_EDITOR], chat.editor_enabled);
    EnableWindow(items[CODUA_MODELS], chat.models_enabled);
    EnableWindow(items[CODUA_ACTIONS], !*chat.pending_id &&
        codua_chat_history_flags(state->history, chat.current_id) != 0);
    if (state->welcome_visible != welcome_visible(state)) xui_win32_demo_layout_window(state);
    InvalidateRect(state->host.window, NULL, FALSE);
    return true;
}

bool xui_win32_demo_show_rename(xui_win32_demo_state *state, bool editing)
{
    const HWND *items = state->controls.items;
    ShowWindow(items[CODUA_ACTIONS], editing ? SW_HIDE : SW_SHOWNA);
    ShowWindow(items[CODUA_RENAME], editing ? SW_SHOWNA : SW_HIDE);
    ShowWindow(items[CODUA_RENAME_SAVE], editing ? SW_SHOWNA : SW_HIDE);
    ShowWindow(items[CODUA_RENAME_CANCEL], editing ? SW_SHOWNA : SW_HIDE);
    if (editing) {
        const char *title = codua_chat_get_state(state->session).title;
        wchar_t *wide = xui_utf8_to_utf16_alloc(title, strlen(title));
        if (!wide) return false;
        SetWindowTextW(items[CODUA_RENAME], wide);
        free(wide);
        SendMessageW(items[CODUA_RENAME], EM_SETSEL, 0, -1);
        SetFocus(items[CODUA_RENAME]);
    }
    return true;
}

bool xui_win32_demo_request_chat(xui_win32_demo_state *state, codua_chat_action action, const char *value,
    xui_chat_error *error)
{
    const codua_chat_result result = codua_chat_request(state->session, action, value,
        xui_win32_demo_selected_profile(state));
    if (result == CODUA_CHAT_FAILED) {
        set_error(error, "Could not request the conversation");
        return false;
    }
    if (result == CODUA_CHAT_CHANGED) {
        xui_win32_demo_show_rename(state, false);
        if (!xui_win32_demo_sync_chat(state)) {
            set_error(error, "Could not update chat status");
            return false;
        }
        if (state->inspector == XUI_INSPECTOR_LOGS && action == CODUA_CHAT_SEND) {
            xui_win32_inspector_schedule_logs(state->settings_inspector);
        }
    }
    return true;
}

void xui_win32_demo_insert_starter(xui_win32_demo_state *state, int id)
{
    static const wchar_t *const prompts[] = {
        L"\r\n\r\n请介绍当前项目的结构、主要模块和运行方式。",
        L"\r\n\r\n我想实现一个新功能。请先查看现有实现，再和我一起明确需求。",
        L"\r\n\r\n请根据下面的现象和日志，帮我定位问题：",
    };
    HWND editor = state->controls.items[CODUA_EDITOR];
    int length = GetWindowTextLengthW(editor);
    SetFocus(editor);
    SendMessageW(editor, EM_SETSEL, length, length);
    SendMessageW(editor, EM_REPLACESEL, TRUE, (LPARAM)(prompts[id - CODUA_START_PROJECT] + (length ? 0 : 4)));
}

bool xui_win32_demo_refresh_workspace(xui_win32_demo_state *state, xui_chat_error *error)
{
    if (!state->workspace) state->workspace = xui_win32_workspace_create();
    if (state->workspace && xui_win32_workspace_refresh(state->workspace, state->controls.tree,
            state->controls.description, state->controls.images, state->workspace_root)) return true;
    set_error(error, "Could not refresh the workspace");
    return false;
}

bool xui_win32_demo_set_workspace(xui_win32_demo_state *state, const wchar_t *root, xui_chat_error *error)
{
    wchar_t *absolute = xui_win32_workspace_absolute(root);
    if (!absolute && root && *root) absolute = xui_win32_workspace_join(L"", root);
    if (!absolute) {
        set_error(error, "Could not resolve the workspace path");
        return false;
    }
    if (state->workspace_root && wcscmp(state->workspace_root, absolute) == 0) {
        free(absolute);
        return true;
    }
    const wchar_t *name = xui_win32_path_name(absolute);
    if (!*name) name = absolute;
    char *label = xui_utf16_to_utf8_alloc(name, wcslen(name));
    bool updated = label && xui_set_text(state->ui, state->view.workspace, label);
    free(label);
    if (!updated) {
        free(absolute);
        set_error(error, "Could not set the workspace name");
        return false;
    }
    free(state->workspace_root);
    state->workspace_root = absolute;
    return state->inspector != XUI_INSPECTOR_WORKSPACE || xui_win32_demo_refresh_workspace(state, error);
}

bool xui_win32_demo_refresh_inspector(xui_win32_demo_state *state, bool from_button, xui_chat_error *error)
{
    if (state->inspector == XUI_INSPECTOR_WORKSPACE) {
        SetWindowTextW(state->controls.title, L"工作区文件");
        return xui_win32_demo_refresh_workspace(state, error);
    }
    xui_win32_inspector_refresh(state->settings_inspector, state->inspector, from_button,
        *codua_chat_get_state(state->session).pending_id != 0);
    return true;
}

bool xui_win32_demo_set_inspector(xui_win32_demo_state *state, xui_win32_inspector_page panel, xui_chat_error *error)
{
    state->inspector = panel;
    if (panel != XUI_INSPECTOR_WORKSPACE) TreeView_SetImageList(state->controls.tree, NULL, TVSIL_NORMAL);
    xui_win32_inspector_reset_logs(state->settings_inspector);
    xui_win32_demo_layout_window(state);
    if (panel != XUI_INSPECTOR_CLOSED) {
        if (!xui_win32_demo_refresh_inspector(state, false, error)) return false;
    } else {
        HWND editor = state->controls.items[CODUA_EDITOR];
        SetFocus(IsWindowEnabled(editor) ? editor : state->host.window);
    }
    RedrawWindow(state->host.window, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    return true;
}

bool xui_win32_demo_pick_workspace(xui_win32_demo_state *state, xui_chat_error *error)
{
    if (!state->session || *codua_chat_get_state(state->session).pending_id) return true;
    wchar_t *path = NULL;
    HRESULT result = xui_win32_pick_path(state->host.window, L"选择工作区目录", state->workspace_root, true, &path);
    bool ok = true;
    if (result == S_OK && path) {
        char *utf8 = xui_utf16_to_utf8_alloc(path, wcslen(path));
        if (utf8) {
            ok = xui_win32_demo_request_chat(state, CODUA_CHAT_WORKSPACE, utf8, error);
            free(utf8);
        } else {
            set_error(error, "Could not encode the workspace path");
            ok = false;
        }
    } else if (result != S_FALSE) {
        xui_set_text(state->ui, state->view.activity, "无法打开目录选择器。");
        InvalidateRect(state->host.window, NULL, FALSE);
    }
    CoTaskMemFree(path);
    return ok;
}

static wchar_t *file_reference(const wchar_t *path, bool quoted, bool separate, bool use_slashes)
{
    const size_t length = wcslen(path);
    const size_t extra = 3 + (quoted ? 2 : 0) + (separate ? 1 : 0);
    if (length > SIZE_MAX / sizeof(wchar_t) - extra) return NULL;
    wchar_t *reference = malloc((length + extra) * sizeof(*reference));
    if (!reference) return NULL;
    wchar_t *out = reference;
    if (separate) *out++ = L' ';
    *out++ = L'@';
    if (quoted) *out++ = L'"';
    for (size_t i = 0; i < length; ++i) *out++ = use_slashes && path[i] == L'\\' ? L'/' : path[i];
    if (quoted) *out++ = L'"';
    *out++ = L' ';
    *out = L'\0';
    return reference;
}

bool xui_win32_demo_append_reference(xui_win32_demo_state *state, xui_chat_error *error)
{
    const HWND editor = state->controls.items[CODUA_EDITOR];
    if (!IsWindowEnabled(editor)) return true;
    wchar_t *path = NULL;
    const HRESULT result = xui_win32_pick_path(state->host.window, NULL, NULL, false, &path);
    if (result != S_OK || !path) {
        CoTaskMemFree(path);
        return true;
    }
    wchar_t *relative = xui_win32_workspace_relative(path, state->workspace_root);
    wchar_t *quoted = file_reference(relative ? relative : path, true, false, false);
    free(relative);
    CoTaskMemFree(path);
    if (!quoted) {
        set_error(error, "Could not allocate the file reference");
        return false;
    }
    SetFocus(editor);
    SendMessageW(editor, EM_REPLACESEL, TRUE, (LPARAM)quoted);
    free(quoted);
    return true;
}

bool xui_win32_demo_activate_inspector(xui_win32_demo_state *state, HTREEITEM item, bool mouse,
    xui_chat_error *error)
{
    TVITEMW selected = {0};
    selected.mask = TVIF_PARAM;
    selected.hItem = item;
    if (!item || !SendMessageW(state->controls.tree, TVM_GETITEMW, 0, (LPARAM)&selected) || !selected.lParam)
        return true;
    if (state->inspector != XUI_INSPECTOR_WORKSPACE) {
        xui_win32_inspector_activate(state->settings_inspector, state->inspector, selected.lParam);
        return true;
    }
    bool directory = false;
    const wchar_t *path = xui_win32_workspace_entry(state->workspace, selected.lParam, &directory, NULL);
    if (!path) return true;
    if (directory) {
        if (xui_win32_workspace_toggle(state->workspace, item, selected.lParam)) return true;
        set_error(error, "Could not expand the workspace directory");
        return false;
    }
    const HWND editor = state->controls.items[CODUA_EDITOR];
    if (!IsWindowEnabled(editor)) return true;
    wchar_t *input = xui_win32_read_control_text(editor);
    if (!input) {
        set_error(error, "Could not read the chat draft");
        return false;
    }
    const size_t length = wcslen(input);
    const bool separate = length && !wcschr(L" \t\r\n", input[length - 1]);
    wchar_t *reference = file_reference(path, wcspbrk(path, L" \t") != NULL, separate, true);
    free(input);
    if (!reference) {
        set_error(error, "Could not allocate the file reference");
        return false;
    }
    SendMessageW(editor, EM_SETSEL, length, length);
    SendMessageW(editor, EM_REPLACESEL, TRUE, (LPARAM)reference);
    free(reference);
    // The tree still processes the mouse click after NM_CLICK returns.
    if (mouse) PostMessageW(state->host.window, XUI_WIN32_FOCUS_COMPOSER, 0, 0);
    else SetFocus(editor);
    return true;
}

bool xui_win32_demo_inspector_notify(xui_win32_demo_state *state, NMHDR *notification, LRESULT *result,
    xui_chat_error *error)
{
    const HWND tree = state->controls.tree;
    *result = 0;
    if (notification->code == NM_CUSTOMDRAW) {
        NMTVCUSTOMDRAW *item = (NMTVCUSTOMDRAW *)notification;
        if (item->nmcd.dwDrawStage == CDDS_PREPAINT) {
            *result = CDRF_NOTIFYITEMDRAW;
        } else if (item->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
            const codua_chat_palette *colors = &state->controls.colors;
            const bool selected = (HTREEITEM)item->nmcd.dwItemSpec == TreeView_GetSelection(tree);
            item->clrText = xui_win32_color(colors->theme.tree.text);
            item->clrTextBk = xui_win32_color(selected ? colors->theme.tree.selected : colors->sidebar);
            item->nmcd.uItemState &= ~(CDIS_SELECTED | CDIS_FOCUS);
            *result = CDRF_NEWFONT;
        }
    } else if (state->inspector == XUI_INSPECTOR_WORKSPACE &&
        (notification->code == TVN_ITEMEXPANDINGW || notification->code == TVN_ITEMEXPANDEDW)) {
        *result = xui_win32_workspace_notify(state->workspace, (const NMTREEVIEWW *)notification);
    } else if (notification->code == NM_CLICK) {
        DWORD cursor = GetMessagePos();
        TVHITTESTINFO hit = {.pt = {GET_X_LPARAM(cursor), GET_Y_LPARAM(cursor)}};
        ScreenToClient(tree, &hit.pt);
        TreeView_HitTest(tree, &hit);
        if (hit.flags & (TVHT_ONITEM | TVHT_ONITEMRIGHT))
            return xui_win32_demo_activate_inspector(state, hit.hItem, true, error);
    } else if (notification->code == TVN_KEYDOWN && ((const NMTVKEYDOWN *)notification)->wVKey == VK_RETURN) {
        return xui_win32_demo_activate_inspector(state, TreeView_GetSelection(tree), false, error);
    }
    return true;
}

typedef struct {
    const wchar_t *query;
    int length;
    bool failed;
} history_search;

static bool history_label_matches(void *context, const char *label)
{
    history_search *search = context;
    if (search->failed) return false;
    wchar_t *wide = xui_utf8_to_utf16_alloc(label, strlen(label));
    if (!wide) {
        search->failed = true;
        return false;
    }
    const bool matched = FindStringOrdinal(FIND_FROMSTART, wide, (int)wcslen(wide),
        search->query, search->length, TRUE) >= 0;
    free(wide);
    return matched;
}

bool xui_win32_demo_refresh_history(xui_win32_demo_state *state, xui_chat_error *error)
{
    const HWND search_control = state->controls.items[CODUA_SEARCH];
    wchar_t *query = search_control ? xui_win32_read_control_text(search_control) : NULL;
    if (search_control && !query) {
        set_error(error, "Could not read the history filter");
        return false;
    }
    history_search search = {query, query ? (int)wcslen(query) : 0, false};
    const char *current_id = codua_chat_get_state(state->session).current_id;
    bool updated = codua_chat_history_show(state->history, state->ui, state->view.history, current_id,
        search.length ? history_label_matches : NULL, &search);
    free(query);
    if (search.failed || !updated) {
        set_error(error, search.failed ? "Could not decode a history label" : "Could not refresh Codua history");
        return false;
    }
    if (state->host.window) InvalidateRect(state->host.window, NULL, FALSE);
    return true;
}

static char *read_editor_utf8(HWND editor)
{
    wchar_t *wide = xui_win32_read_control_text(editor);
    if (!wide) return NULL;
    char *text = xui_utf16_to_utf8_alloc(wide, wcslen(wide));
    free(wide);
    return text;
}

bool xui_win32_demo_editor_action(xui_win32_demo_state *state, codua_chat_action action, xui_chat_error *error)
{
    const HWND edit = state->controls.items[action == CODUA_CHAT_RENAME ? CODUA_RENAME : CODUA_EDITOR];
    char *text = read_editor_utf8(edit);
    if (!text) {
        set_error(error, "Could not encode the chat input");
        return false;
    }
    bool ok = xui_win32_demo_request_chat(state, action, text, error);
    free(text);
    return ok;
}

bool xui_win32_demo_send_button(xui_win32_demo_state *state, xui_chat_error *error)
{
    const codua_chat_state chat = codua_chat_get_state(state->session);
    if (chat.send == CODUA_CHAT_SEND_READY) return xui_win32_demo_editor_action(state, CODUA_CHAT_SEND, error);
    if (chat.send != CODUA_CHAT_SEND_STOP) return true;
    const codua_chat_result stopped = codua_chat_stop(state->session);
    if (stopped == CODUA_CHAT_FAILED) {
        set_error(error, "Could not request cancellation");
        return false;
    }
    if (stopped == CODUA_CHAT_CHANGED && !xui_win32_demo_sync_chat(state)) {
        set_error(error, "Could not update chat status");
        return false;
    }
    return true;
}

static UINT show_chat_menu(const xui_win32_demo_state *state, POINT screen, UINT alignment,
    const xui_win32_popup_menu_item *items, size_t count)
{
    const codua_chat_palette *colors = &state->controls.colors;
    const xui_win32_popup_menu_style style = {{XUI_WIN32_CHAT_POPUP_RADIUS, colors->field, colors->outline},
        colors->theme.tree.selected, colors->theme.tree.hover, colors->theme.tree.text};
    return xui_win32_popup_menu_show(state->host.window, state->controls.items[CODUA_CLASSIC_MENU], screen,
        alignment, items, count, style);
}

static bool copy_transcript(xui_win32_demo_state *state, bool *copied, xui_chat_error *error)
{
    *copied = false;
    const xui_widget_id transcript = state->view.transcript;
    if (state->conversation_test) {
        char *text = NULL;
        if (!xui_tree_read_selection(state->ui, transcript, &text)) {
            set_error(error, "Could not allocate selected transcript text");
            return false;
        }
        if (!text) return true;
        free(state->test_copied_text);
        state->test_copied_text = text;
    } else {
        const HRESULT status = xui_win32_copy_tree_selection(state->host.window, state->ui, transcript);
        if (status == S_FALSE) return true;
        if (status == E_FAIL) {
            MessageBeep(MB_ICONWARNING);
        } else if (FAILED(status)) {
            set_error(error, status == E_OUTOFMEMORY ?
                "Could not allocate selected transcript text" : "Could not decode selected transcript text");
            return false;
        }
    }
    *copied = true;
    return true;
}

bool xui_win32_demo_transcript_contains(const xui_win32_demo_state *state, POINT local)
{
    xui_rect bounds;
    if (!state->session || !xui_get_visible_bounds(state->ui, state->view.transcript_frame, &bounds)) return false;
    const float scale = GetDpiForWindow(state->host.window) / 96.0f;
    if (!scale) return false;
    const float x = local.x / scale, y = local.y / scale;
    return x >= bounds.x && x < bounds.x + bounds.width && y >= bounds.y && y < bounds.y + bounds.height;
}

bool xui_win32_demo_transcript_menu(xui_win32_demo_state *state, POINT screen, bool *handled, xui_chat_error *error)
{
    *handled = false;
    if (screen.x == -1 && screen.y == -1) {
        xui_rect bounds;
        if (!xui_tree_copy_text(state->ui, state->view.transcript, NULL, 0) ||
            !xui_get_visible_bounds(state->ui, state->view.transcript_frame, &bounds)) return true;
        const float scale = GetDpiForWindow(state->host.window) / 96.0f;
        screen = (POINT){lroundf(bounds.x * scale), lroundf(bounds.y * scale)};
        if (!ClientToScreen(state->host.window, &screen)) return true;
    } else {
        POINT local = screen;
        if (!ScreenToClient(state->host.window, &local) || !xui_win32_demo_transcript_contains(state, local))
            return true;
    }
    *handled = true;
    if (!xui_tree_copy_text(state->ui, state->view.transcript, NULL, 0)) return true;
    const xui_win32_popup_menu_item item = {.command = 1, .label = L"复制"};
    bool copied;
    return show_chat_menu(state, screen, TPM_LEFTALIGN, &item, 1) != 1 || copy_transcript(state, &copied, error);
}

typedef struct {
    xui_win32_demo_state *state;
    xui_chat_error *error;
    bool success;
} send_shortcut;

static void send_from_shortcut(void *context)
{
    send_shortcut *send = context;
    send->success = xui_win32_demo_editor_action(send->state, CODUA_CHAT_SEND, send->error);
}

bool xui_win32_demo_shortcut(xui_win32_demo_state *state, const MSG *message, bool *handled, xui_chat_error *error)
{
    *handled = false;
    const HWND window = state->host.window;
    const HWND source = message->hwnd;
    if (!state->session || message->message != WM_KEYDOWN || !source || xui_win32_edit_is_composing(source) ||
        (source != window && !IsChild(window, source))) return true;
    if (message->wParam == VK_F5 && state->inspector == XUI_INSPECTOR_WORKSPACE) {
        *handled = true;
        return (message->lParam & (1L << 30)) || xui_win32_demo_refresh_workspace(state, error);
    }
    if (message->wParam == VK_ESCAPE && state->inspector != XUI_INSPECTOR_CLOSED &&
        (source == state->controls.tree || source == state->controls.action || source == state->controls.close)) {
        *handled = true;
        return xui_win32_demo_set_inspector(state, XUI_INSPECTOR_CLOSED, error);
    }
    xui_input_event event;
    if (!xui_win32_key_event(message->message, message->wParam, message->lParam, &event)) return true;
    if (event.data.key.code == XUI_KEY_C && event.modifiers == XUI_MOD_CONTROL &&
        xui_tree_copy_text(state->ui, state->view.transcript, NULL, 0)) {
        if (!event.data.key.repeat) return copy_transcript(state, handled, error);
        *handled = true;
        return true;
    }
    send_shortcut send = {state, error, true};
    const xui_button_action action = {XUI_KEY_ENTER, XUI_MOD_CONTROL, send_from_shortcut, &send};
    *handled = xui_dispatch_button_shortcut(&action, &event, codua_chat_get_state(state->session).send == CODUA_CHAT_SEND_READY);
    return send.success;
}

static bool apply_palette(void *context, codua_chat_theme theme, const xui_win32_palette *palette)
{
    xui_win32_demo_state *state = context;
    return xui_win32_chat_controls_set_theme(&state->controls, state->host.window, state->ui, &state->view,
        theme, palette, NULL);
}

bool xui_win32_demo_edit_palette(xui_win32_demo_state *state, const wchar_t *key, xui_chat_error *error)
{
    const codua_chat_theme theme = state->controls.theme;
    const xui_win32_form_style style = xui_win32_settings_form_style(&state->controls.colors);
    if (xui_win32_edit_palette(state->host.window, theme, key, &style, &state->palette_overrides[theme],
            apply_palette, state)) return true;
    set_error(error, "Could not restore the chat theme");
    return false;
}

bool xui_win32_demo_choose_theme(xui_win32_demo_state *state, xui_chat_error *error)
{
    RECT bounds = {0};
    GetWindowRect(state->controls.items[CODUA_CLASSIC_MENU], &bounds);
    const codua_chat_theme theme = state->controls.theme;
    const xui_win32_popup_menu_item items[] = {
        {1, L"深色", theme == CODUA_THEME_DARK, false}, {2, L"浅色", theme == CODUA_THEME_LIGHT, false},
        {3, L"经典浅色", theme == CODUA_THEME_CLASSIC, false}, {4, L"编辑当前配色…", false, false},
    };
    const UINT chosen = show_chat_menu(state, (POINT){bounds.left, bounds.bottom}, TPM_LEFTALIGN,
        items, sizeof(items) / sizeof(*items));
    if (!chosen) return true;
    if (chosen == 4) return xui_win32_demo_edit_palette(state, NULL, error);
    const codua_chat_theme next = (codua_chat_theme)(chosen - 1);
    if (next != theme && !xui_win32_chat_controls_set_theme(&state->controls, state->host.window, state->ui,
            &state->view, next, &state->palette_overrides[next], error)) return false;
    xui_win32_save_chat_theme(next);
    return true;
}

typedef struct {
    xui_win32_demo_state *state;
    const char *id;
    xui_chat_error *error;
    bool ok;
} delete_request;

static void confirm_delete(void *context)
{
    delete_request *request = context;
    const codua_chat_state current = codua_chat_get_state(request->state->session);
    if (!*current.pending_id && strcmp(current.current_id, request->id) == 0 &&
        codua_chat_history_flags(request->state->history, current.current_id)) {
        request->ok = xui_win32_demo_request_chat(request->state, CODUA_CHAT_DELETE, NULL, request->error);
    }
}

bool xui_win32_demo_confirm_delete(xui_win32_demo_state *state, xui_chat_error *error)
{
    const codua_chat_state chat = codua_chat_get_state(state->session);
    if (*chat.pending_id || !codua_chat_history_flags(state->history, chat.current_id)) return true;
    char *id = xui_copy_string(chat.current_id);
    if (!id) {
        set_error(error, "Could not retain the conversation ID");
        return false;
    }
    delete_request request = {state, id, error, true};
    xui_win32_confirm(state->host.window, L"确定删除此会话？", confirm_delete, &request);
    free(id);
    return request.ok;
}

bool xui_win32_demo_history_actions(xui_win32_demo_state *state, xui_chat_error *error)
{
    const codua_chat_state chat = codua_chat_get_state(state->session);
    const unsigned flags = codua_chat_history_flags(state->history, chat.current_id);
    if (*chat.pending_id || !flags) return true;
    RECT bounds = {0};
    GetWindowRect(state->controls.items[CODUA_ACTIONS], &bounds);
    const xui_win32_popup_menu_item items[] = {
        {1, flags & CODUA_HISTORY_PINNED ? L"取消置顶" : L"置顶", false, false},
        {2, L"重命名", false, false}, {3, L"删除", false, false},
    };
    const UINT chosen = show_chat_menu(state, (POINT){bounds.right, bounds.bottom}, TPM_RIGHTALIGN,
        items, sizeof(items) / sizeof(*items));
    if (chosen == 1) return xui_win32_demo_request_chat(state, CODUA_CHAT_PIN, NULL, error);
    if (chosen == 2 && !xui_win32_demo_show_rename(state, true)) {
        set_error(error, "Could not decode the conversation title");
        return false;
    }
    return chosen != 3 || xui_win32_demo_confirm_delete(state, error);
}

static bool classic_settings(xui_win32_demo_state *state, xui_chat_error *error)
{
    RECT button = {0}, window = {0};
    GetWindowRect(state->controls.items[CODUA_CLASSIC_MENU], &button);
    GetWindowRect(state->host.window, &window);
    const xui_win32_popup_menu_item items[] = {
        {1, L"工作区文件", false, false}, {2, L"模型设置", false, false}, {3, L"工具与 MCP", false, false},
        {4, L"API 请求记录", false, false}, {5, L"外观设置", false, false},
    };
    const POINT screen = {window.right - MulDiv(4, GetDpiForWindow(state->host.window), 96), button.bottom};
    const UINT chosen = show_chat_menu(state, screen, TPM_RIGHTALIGN, items, sizeof(items) / sizeof(*items));
    if (!chosen) return true;
    if (chosen == 5) return xui_win32_demo_choose_theme(state, error);
    const xui_win32_inspector_page panels[] = {
        XUI_INSPECTOR_WORKSPACE, XUI_INSPECTOR_MODELS, XUI_INSPECTOR_TOOLS, XUI_INSPECTOR_LOGS,
    };
    const xui_win32_inspector_page panel = panels[chosen - 1];
    return xui_win32_demo_set_inspector(state, state->inspector == panel ? XUI_INSPECTOR_CLOSED : panel, error);
}

bool xui_win32_demo_classic_command(xui_win32_demo_state *state, HWND control, bool *handled, xui_chat_error *error)
{
    *handled = control != NULL;
    if (!control) return true;
    const HWND window = state->host.window;
    const HWND *items = state->controls.items;
    if (control == items[CODUA_CLASSIC_SIDEBAR]) {
        state->sidebar_visible = !state->sidebar_visible;
        xui_win32_demo_layout_window(state);
        InvalidateRect(window, NULL, FALSE);
    } else if (control == items[CODUA_CLASSIC_MENU]) {
        return classic_settings(state, error);
    } else if (control == items[CODUA_CLASSIC_MINIMIZE]) {
        ShowWindow(window, SW_MINIMIZE);
    } else if (control == items[CODUA_CLASSIC_MAXIMIZE]) {
        ShowWindow(window, IsZoomed(window) ? SW_RESTORE : SW_MAXIMIZE);
    } else if (control == items[CODUA_CLASSIC_CLOSE]) {
        PostMessageW(window, WM_CLOSE, 0, 0);
    } else if (control == items[CODUA_CLASSIC_TAB]) {
        SetFocus(items[CODUA_MODELS]);
        SendMessageW(items[CODUA_MODELS], CB_SHOWDROPDOWN, TRUE, 0);
    } else if (control == items[CODUA_CLASSIC_COLLAPSE]) {
        state->history_collapsed = !state->history_collapsed;
        if (!xui_tree_expand_all(state->ui, state->view.history, !state->history_collapsed)) {
            set_error(error, "Could not expand the chat history");
            return false;
        }
        SetWindowTextW(control, state->history_collapsed ? L"展开" : L"折叠");
        InvalidateRect(window, NULL, FALSE);
    } else if (control == items[CODUA_CLASSIC_ATTACH]) {
        return xui_win32_demo_append_reference(state, error);
    } else {
        *handled = false;
    }
    return true;
}

bool xui_win32_demo_draw_frame(xui_win32_demo_state *state, bool present, bool *rendered, xui_chat_error *error)
{
    xui_win32_host *host = &state->host;
    xui_d3d11_viewport viewport;
    *rendered = false;
    if (!xui_d3d11_window_viewport(host->window, &viewport)) return true;
    HRESULT prepared = xui_d3d11_prepare_swap_target(host->renderer, (IDXGISwapChain *)host->swap_chain,
        viewport.pixel_width, viewport.pixel_height, viewport.dpi);
    if (!check_graphics(prepared, "Prepare the D3D11 swap chain target", error)) return false;
    if (prepared == S_OK) {
        state->dpi = (float)viewport.dpi;
        if (host->history) xui_win32_demo_layout(state, viewport.logical_width, viewport.logical_height, viewport.dpi);
        else xui_resize(state->ui, viewport.logical_width, viewport.logical_height);
    }
    if (!check_graphics(xui_d3d11_draw_swap_target(host->renderer, state->ui), "Draw xui frame", error)) return false;
    if (present && !check_graphics(xui_win32_host_present(host, 1), "Present D3D11 frame", error)) return false;
    *rendered = true;
    return true;
}

static bool finish_preview(xui_win32_demo_state *state, const codua_chat_reply *reply,
    const codua_chat_state *before, xui_chat_error *error)
{
    if (!xui_win32_demo_sync_chat(state)) {
        set_error(error, "Could not update chat status");
        return false;
    }
    if (*codua_chat_get_state(state->session).pending_id) return xui_win32_demo_show_rename(state, false);
    if (!xui_win32_demo_refresh_history(state, error)) return false;
    if ((state->inspector == XUI_INSPECTOR_TOOLS || state->inspector == XUI_INSPECTOR_LOGS) &&
        !xui_win32_demo_refresh_inspector(state, false, error)) return false;
    if (before->send == CODUA_CHAT_SEND_DISABLED && strcmp(reply->resolved_id, "new") == 0 &&
        GetFocus() == state->host.window) {
        SetFocus(state->controls.items[CODUA_EDITOR]);
    }
    return true;
}

bool xui_win32_demo_apply_preview(xui_win32_demo_state *state, const char *bytes, size_t size,
    bool streaming, const wchar_t *path, bool *accepted, xui_chat_error *error)
{
    *accepted = false;
    if (streaming && size == state->last_stream_size &&
        (!size || memcmp(bytes, state->last_stream, size) == 0)) return true;
    const codua_chat_state before = codua_chat_get_state(state->session);
    codua_chat_packet *decoded = NULL;
    const codua_chat_packet_result result = codua_chat_decode_preview(bytes, size, before.pending_id, &decoded);
    if (result == CODUA_CHAT_PACKET_NO_MEMORY) {
        set_error(error, "Could not allocate the Codua preview");
        return false;
    }
    if (result != CODUA_CHAT_PACKET_OK) return true;
    const codua_chat_reply *reply = codua_chat_packet_reply(decoded);
    bool ok = true;
    char *stream = NULL, *draft = NULL;
    const HWND editor = state->controls.items[CODUA_EDITOR];
    if (streaming != (reply->kind == CODUA_CHAT_STREAM) ||
        !codua_chat_accepts(state->session, reply->token, reply->kind)) goto done;
    if (streaming) {
        stream = size < SIZE_MAX ? malloc(size + 1) : NULL;
        if (!stream) {
            set_error(error, "Could not retain the Codua stream preview");
            ok = false;
            goto done;
        }
        memcpy(stream, bytes, size);
        stream[size] = '\0';
    } else {
        if (!state->embedded) {
            if (!DeleteFileW(path)) goto done;
            DeleteFileW(state->paths->stream);
        }
        free(state->last_stream);
        state->last_stream = NULL;
        state->last_stream_size = 0;
        const codua_chat_catalog *catalog = codua_chat_packet_catalog(decoded);
        if (catalog && !xui_win32_demo_replace_history(state, catalog)) {
            set_error(error, "Could not allocate Codua history");
            ok = false;
            goto done;
        }
    }
    const bool save = reply->kind == CODUA_CHAT_IDLE && *before.current_id &&
        strcmp(before.current_id, "new") != 0 && strcmp(before.current_id, reply->resolved_id) != 0;
    if (save && !(draft = read_editor_utf8(editor))) {
        set_error(error, "Could not encode the chat draft");
        ok = false;
        goto done;
    }
    const char *editor_update = NULL;
    if (codua_chat_receive(state->session, reply, draft ? draft : "",
            streaming ? 0 : xui_win32_demo_selected_profile(state), &editor_update) != CODUA_CHAT_CHANGED) {
        set_error(error, "Could not apply the conversation update");
        ok = false;
        goto done;
    }
    if (editor_update) {
        wchar_t *wide = xui_utf8_to_utf16_alloc(editor_update, strlen(editor_update));
        if (!wide) {
            set_error(error, "Could not decode the chat draft");
            ok = false;
            goto done;
        }
        SetWindowTextW(editor, wide);
        free(wide);
    }
    const char *workspace = codua_chat_packet_workspace(decoded);
    if (!streaming && workspace) {
        wchar_t *wide = xui_utf8_to_utf16_alloc(workspace, strlen(workspace));
        if (!wide) {
            set_error(error, "Could not decode the workspace path");
            ok = false;
            goto done;
        }
        ok = xui_win32_demo_set_workspace(state, wide, error);
        free(wide);
        if (!ok) goto done;
    }
    *accepted = true;
    if (streaming) {
        free(state->last_stream);
        state->last_stream = stream;
        state->last_stream_size = size;
        stream = NULL;
        InvalidateRect(state->host.window, NULL, FALSE);
        if (state->checks.preview && state->conversation_test && !state->test_stream_seen &&
            strstr(state->last_stream, "模拟流式片段")) {
            ok = state->checks.preview(state->checks.context, reply, true, error);
        }
    } else {
        ok = finish_preview(state, reply, &before, error);
        if (ok && state->checks.preview && !*codua_chat_get_state(state->session).pending_id) {
            ok = state->checks.preview(state->checks.context, reply, false, error);
        }
    }
done:
    free(draft);
    free(stream);
    codua_chat_packet_dispose(&decoded);
    return ok;
}

bool xui_win32_demo_read_preview(xui_win32_demo_state *state, bool streaming, bool *accepted,
    xui_chat_error *error)
{
    const wchar_t *path = streaming ? state->paths->stream : state->paths->preview;
    char *bytes = NULL;
    size_t size = 0;
    *accepted = false;
    if (xui_read_file(path, SIZE_MAX, &bytes, &size) != XUI_FILE_OK) return true;
    bool ok = xui_win32_demo_apply_preview(state, bytes, size, streaming, path, accepted, error);
    free(bytes);
    return ok;
}

static bool demo_shortcut_message(void *context, const MSG *message, bool *handled, xui_chat_error *error)
{
    return xui_win32_demo_shortcut(context, message, handled, error);
}

static unsigned dispatch_input(void *context, const xui_input_event *event)
{
    xui_win32_demo_state *state = context;
    unsigned result = xui_dispatch_input(state->ui, event);
    if (state->widget_failed) {
        state->widget_failed = false;
        if (!state->input_failed) set_error(&state->input_error, "xui widget operation failed");
        state->input_failed = true;
    }
    if (state->input_failed) return XUI_INPUT_HANDLED;
    if (result & XUI_INPUT_REDRAW) InvalidateRect(state->host.window, NULL, FALSE);
    if (!(result & XUI_INPUT_HANDLED) && state->session && event->type == XUI_INPUT_KEY_DOWN &&
        event->data.key.code == XUI_KEY_ESCAPE) {
        PostMessageW(state->host.window, WM_CLOSE, 0, 0);
        result |= XUI_INPUT_HANDLED;
    }
    return result;
}

static bool demo_command(xui_win32_demo_state *state, HWND control, WORD code, bool *handled, xui_chat_error *error)
{
    *handled = control != NULL;
    if (!control) return true;
    const HWND *items = state->controls.items;
    if (code == BN_CLICKED) {
        if (control == state->controls.close) return xui_win32_demo_set_inspector(state, XUI_INSPECTOR_CLOSED, error);
        if (control == state->controls.action) return xui_win32_demo_refresh_inspector(state, true, error);
        if (state->session) {
            if (!xui_win32_demo_classic_command(state, control, handled, error)) return false;
            if (*handled) return true;
            *handled = true;
        }
        if (items[CODUA_START_PROJECT] && state->welcome_visible) {
            for (int id = CODUA_START_PROJECT; id <= CODUA_START_DEBUG; ++id) {
                if (control != items[id]) continue;
                xui_win32_demo_insert_starter(state, id);
                return true;
            }
        }
        if (control == items[CODUA_SEND]) return xui_win32_demo_send_button(state, error);
        if (control == items[CODUA_ACTIONS]) return xui_win32_demo_history_actions(state, error);
        if (control == items[CODUA_RENAME_SAVE]) return xui_win32_demo_editor_action(state, CODUA_CHAT_RENAME, error);
        if (control == items[CODUA_RENAME_CANCEL]) {
            xui_win32_demo_show_rename(state, false);
            InvalidateRect(state->host.window, NULL, FALSE);
            return true;
        }
    }
    if (control == items[CODUA_MODELS]) {
        InvalidateRect(control, NULL, FALSE);
        if (code != CBN_SELCHANGE || xui_win32_inspector_update_model_tab(state->settings_inspector)) return true;
        set_error(error, "Could not update the model title");
        return false;
    }
    if (code == EN_CHANGE) {
        if (control == items[CODUA_SEARCH]) return xui_win32_demo_refresh_history(state, error);
        if (control == items[CODUA_EDITOR]) {
            xui_win32_edit_scrollbar_sync(state->controls.scrollbar);
            return true;
        }
    }
    *handled = false;
    return true;
}

static bool demo_timer(xui_win32_demo_state *state, WPARAM timer, xui_chat_error *error)
{
    if (timer == 2 && state->test_rounded_menu) {
        EndMenu();
        return true;
    }
    if (timer != 1 || !state->host.history) return true;
    if (!state->embedded) {
        if (GetFileAttributesW(state->paths->catalog) == INVALID_FILE_ATTRIBUTES ||
            GetFileAttributesW(state->paths->stop) != INVALID_FILE_ATTRIBUTES) {
            PostMessageW(state->host.window, WM_CLOSE, 0, 0);
            return true;
        }
        const codua_chat_state chat = codua_chat_get_state(state->session);
        if (*chat.pending_id) {
            bool accepted;
            if (!xui_win32_demo_read_preview(state, false, &accepted, error) ||
                (!accepted && (chat.send == CODUA_CHAT_SEND_STOP || chat.send == CODUA_CHAT_SEND_STOPPING) &&
                !xui_win32_demo_read_preview(state, true, &accepted, error))) return false;
        }
    }
    if (state->test_tools_phase && state->checks.tools_tick &&
        !state->checks.tools_tick(state->checks.context, error)) return false;
    xui_win32_inspector_poll(state->settings_inspector, state->inspector,
        *codua_chat_get_state(state->session).pending_id != 0);
    return true;
}

static void drag_history(void *context, xui_point point)
{
    xui_win32_demo_state *state = context;
    if (codua_chat_drag_history(&state->view, state->ui, point)) {
        xui_win32_demo_layout_window(state);
        InvalidateRect(state->host.window, NULL, FALSE);
    }
}

static bool demo_window_message(void *context, UINT message, WPARAM wparam, LPARAM lparam,
    LRESULT *result, xui_chat_error *error)
{
    xui_win32_demo_state *state = context;
    xui_win32_chat_controls *controls = &state->controls;
    const HWND window = state->host.window;
    *result = 0;
    if (state->session) {
        xui_splitter *splitter = &state->view.history_splitter;
        xui_rect bounds = {0};
        if (!splitter->dragging &&
            (message == WM_SETCURSOR || message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK)) {
            codua_chat_history_splitter(&state->view, state->ui, &bounds);
        }
        if (xui_win32_splitter_message(window, splitter, bounds, message, wparam, lparam, drag_history, state)) {
            *result = message == WM_SETCURSOR ? TRUE : 0;
            return true;
        }
    }
    const bool primary_down = message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK;
    const bool preserve_focus = primary_down &&
        xui_win32_demo_transcript_contains(state, (POINT){GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)});
    if (state->session && ((primary_down && !preserve_focus) ||
        (message == WM_PARENTNOTIFY && LOWORD(wparam) == WM_LBUTTONDOWN))) {
        xui_win32_chat_clear_transcript_selection(controls);
    }
    bool handled = xui_win32_input_message(state->input, window, message, wparam, lparam, preserve_focus,
        dispatch_input, state, result);
    if (state->input_failed) {
        state->input_failed = false;
        if (error) *error = state->input_error;
        return false;
    }
    if (handled) return true;

    switch (message) {
    case WM_NCCALCSIZE:
        if (!state->session) break;
        if (IsZoomed(window)) {
            MONITORINFO monitor = {.cbSize = sizeof(monitor)};
            RECT *rect = wparam ? &((NCCALCSIZE_PARAMS *)lparam)->rgrc[0] : (RECT *)lparam;
            if (GetMonitorInfoW(MonitorFromRect(rect, MONITOR_DEFAULTTONEAREST), &monitor)) *rect = monitor.rcWork;
        }
        return true;
    case WM_NCHITTEST:
        if (!state->session) break;
        *result = xui_win32_chat_hit_test(window, state->ui, &state->view, lparam);
        return true;
    case WM_ENTERIDLE:
        if (wparam != MSGF_MENU || !state->test_rounded_menu || !state->checks.menu) break;
        if (!state->checks.menu(state->checks.context, (HWND)lparam, error)) return false;
        EndMenu();
        return true;
    case WM_ERASEBKGND:
        *result = 1;
        return true;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORLISTBOX:
        if (!controls->field_brush) break;
        {
            HDC dc = (HDC)wparam;
            HWND child = (HWND)lparam;
            bool search = child && (child == controls->items[CODUA_SEARCH] ||
                child == controls->title || child == controls->description);
            SetBkColor(dc, xui_win32_color(search ? controls->colors.sidebar : controls->colors.field));
            SetTextColor(dc, xui_win32_color(controls->colors.theme.tree.text));
            *result = (LRESULT)(search ? controls->search_brush : controls->field_brush);
            return true;
        }
    case WM_DRAWITEM: {
        const DRAWITEMSTRUCT *item = (const DRAWITEMSTRUCT *)lparam;
        if (!xui_win32_paint_combo_item(item) &&
            !(controls->field_brush && xui_win32_chat_controls_paint(controls, item))) break;
        *result = TRUE;
        return true;
    }
    case WM_MEASUREITEM: {
        MEASUREITEMSTRUCT *item = (MEASUREITEMSTRUCT *)lparam;
        if (!controls->field_brush || item->CtlType != ODT_COMBOBOX) break;
        item->itemHeight = MulDiv(26, GetDpiForWindow(window), 96);
        *result = TRUE;
        return true;
    }
    case WM_CONTEXTMENU:
        if ((HWND)wparam != window || !state->session) break;
        if (!xui_win32_demo_transcript_menu(state, (POINT){GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)}, &handled, error))
            return false;
        if (handled) return true;
        break;
    case WM_SIZE:
        if (controls->items[CODUA_EDITOR]) xui_win32_demo_layout_window(state);
        InvalidateRect(window, NULL, FALSE);
        return true;
    case XUI_WIN32_FOCUS_COMPOSER:
        if (IsWindowEnabled(controls->items[CODUA_EDITOR])) SetFocus(controls->items[CODUA_EDITOR]);
        return true;
    case XUI_WIN32_PICK_WORKSPACE:
        return xui_win32_demo_pick_workspace(state, error);
    case WM_NOTIFY:
        if (!controls->tree || ((const NMHDR *)lparam)->hwndFrom != controls->tree) break;
        return xui_win32_demo_inspector_notify(state, (NMHDR *)lparam, result, error);
    case WM_COMMAND:
        if (!demo_command(state, (HWND)lparam, HIWORD(wparam), &handled, error)) return false;
        if (handled) return true;
        break;
    case WM_GETMINMAXINFO: {
        if (!state->host.history) break;
        UINT dpi = GetDpiForWindow(window);
        if (dpi) {
            MINMAXINFO *limits = (MINMAXINFO *)lparam;
            limits->ptMinTrackSize.x = MulDiv(800, dpi, 96);
            limits->ptMinTrackSize.y = MulDiv(300, dpi, 96);
        }
        return true;
    }
    case WM_DPICHANGED: {
        if (controls->font) xui_win32_chat_controls_set_font(controls, HIWORD(wparam),
            state->inspector == XUI_INSPECTOR_WORKSPACE);
        const RECT *suggested = (const RECT *)lparam;
        SetWindowPos(window, NULL, suggested->left, suggested->top,
            suggested->right - suggested->left, suggested->bottom - suggested->top, SWP_NOACTIVATE | SWP_NOZORDER);
        if (controls->font) xui_win32_demo_layout_window(state);
        InvalidateRect(window, NULL, FALSE);
        return true;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint = {0};
        BeginPaint(window, &paint);
        EndPaint(window, &paint);
        bool rendered;
        return state->host.failed || !state->host.swap_chain || xui_win32_demo_draw_frame(state, true, &rendered, error);
    }
    case WM_TIMER:
        return demo_timer(state, wparam, error);
    case WM_DESTROY:
        if (state->host.history) KillTimer(window, 1);
        if (!state->embedded) PostQuitMessage(0);
        return true;
    default:
        break;
    }
    *result = DefWindowProcW(window, message, wparam, lparam);
    return true;
}

static bool initialize_chat_controls(xui_win32_demo_state *state, HINSTANCE instance, xui_chat_error *error)
{
    xui_win32_chat_controls *controls = &state->controls;
    const HWND window = state->host.window;
    const codua_chat_theme theme = controls->theme;
    if (!xui_win32_chat_controls_set_theme(controls, window, state->ui, &state->view, theme,
            &state->palette_overrides[theme], error) ||
        !xui_win32_chat_controls_create(controls, window, instance, state->ui, state->view.transcript, error) ||
        !xui_win32_chat_inspector_create(controls, window, instance, error)) return false;
    const HWND combo = controls->items[CODUA_MODELS];
    const xui_win32_inspector_config config = {
        window, controls->tree, controls->title, controls->description, controls->action, combo,
        controls->items[CODUA_CLASSIC_TAB], &controls->colors, state->settings_port,
        state->paths ? state->paths->route : L"", state->embedded ? state->settings : NULL, state->settings_context,
    };
    state->settings_inspector = xui_win32_inspector_create(&config);
    if (!state->settings_inspector) {
        set_error(error, "Could not create the settings inspector");
        return false;
    }
    if (!xui_win32_demo_set_workspace(state, NULL, error)) return false;
    if (!xui_win32_chat_controls_set_font(controls, GetDpiForWindow(window), false)) {
        set_error(error, "Could not set the chat control font");
        return false;
    }
    if (!xui_win32_create_tooltip(window, controls->items[CODUA_ACTIONS], instance, L"会话操作")) {
        set_error(error, "Could not create the conversation actions tooltip");
        return false;
    }
    if (!xui_win32_chat_controls_attach_scrollbar(controls, instance)) {
        set_error(error, "Could not create the composer scrollbar");
        return false;
    }
    const size_t profiles = codua_chat_history_profile_count(state->history);
    for (size_t i = 0; i < profiles; ++i) {
        const char *name = codua_chat_history_profile(state->history, i);
        wchar_t *wide = xui_utf8_to_utf16_alloc(name, strlen(name));
        if (!wide) {
            set_error(error, "Could not decode a model name");
            return false;
        }
        SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)wide);
        free(wide);
    }
    SendMessageW(combo, CB_SETCURSEL, 0, 0);
    if (!xui_win32_inspector_update_model_tab(state->settings_inspector)) {
        set_error(error, "Could not update the model title");
        return false;
    }
    xui_win32_demo_layout_window(state);
    if (!xui_win32_demo_sync_chat(state)) {
        set_error(error, "Could not update chat status");
        return false;
    }
    if (SetTimer(window, 1, 80, NULL)) return true;
    set_error(error, "Could not monitor the Codua history window");
    return false;
}

static bool initialize_demo(xui_win32_demo_state *state, HINSTANCE instance, const xui_win32_demo_config *config,
    xui_chat_error *error)
{
    if (state->host.history) {
        if (!xui_win32_demo_configure_chat(state, config, error) || !xui_win32_demo_refresh_history(state, error))
            return false;
    } else if (!xui_win32_demo_configure_widgets(state)) {
        set_error(error, "Could not configure demonstration widgets");
        return false;
    }
    for (size_t i = 0; i < CODUA_THEME_COUNT; ++i) {
        state->palette_overrides[i] = state->host.history && !state->self_test ?
            xui_win32_load_palette((codua_chat_theme)i, NULL) : xui_win32_palette_default();
    }
    if (state->host.history && !state->self_test) state->controls.theme = xui_win32_load_chat_theme();
    if (!xui_win32_host_open(&state->host, instance, error) ||
        (state->host.history && !initialize_chat_controls(state, instance, error)) ||
        !xui_win32_host_open_graphics(&state->host, error)) return false;
    if (!state->session) return true;
    const xui_text_layout layout = xui_d3d11_wrapped_text_layout(state->host.renderer);
    if (!xui_tree_set_text_layout(state->ui, state->view.transcript, &layout)) {
        set_error(error, "Could not enable transcript wrapping and selection");
        return false;
    }
    if (!state->embedded) {
        static const char capabilities[] = "user-bubbles\nmarkdown-blocks\n";
        if (!xui_write_file_atomic(state->paths->wrap, capabilities, sizeof(capabilities) - 1)) {
            set_error(error, "Could not advertise transcript wrapping support");
            return false;
        }
        state->wrap_published = true;
    }
    return true;
}

struct xui_win32_chat {
    xui_win32_demo_state state;
};

xui_win32_chat *xui_win32_demo_create(HINSTANCE instance, const xui_win32_demo_config *config, xui_chat_error *error)
{
    xui_win32_chat *chat = calloc(1, sizeof(*chat));
    if (!chat) {
        set_error(error, "Could not allocate Win32 chat state");
        return NULL;
    }
    xui_win32_demo_state *state = &chat->state;
    if (!xui_win32_demo_state_init(state, config, (xui_color){20, 27, 39, 255})) {
        set_error(error, "Could not allocate Win32 chat state");
        goto failed;
    }
    state->host.embedded = state->embedded;
    state->host.history = state->embedded || state->paths;
    state->host.self_test = state->self_test;
    if (state->self_test) xui_win32_demo_tests_attach(state);
    if (initialize_demo(state, instance, config, error)) return chat;
failed:
    xui_win32_demo_destroy(chat);
    return NULL;
}

void xui_win32_demo_destroy(xui_win32_chat *chat)
{
    xui_win32_demo_state_dispose(&chat->state);
    free(chat);
}

xui_win32_host *xui_win32_demo_host(xui_win32_chat *chat) { return &chat->state.host; }

const xui_win32_host *xui_win32_demo_host_const(const xui_win32_chat *chat) { return &chat->state.host; }

HWND xui_win32_demo_popup(const xui_win32_chat *chat)
{
    COMBOBOXINFO models = {.cbSize = sizeof(models)};
    const HWND combo = chat->state.controls.items[CODUA_MODELS];
    return combo && GetComboBoxInfo(combo, &models) ? models.hwndList : NULL;
}

bool xui_win32_demo_test(xui_win32_chat *chat, bool history, xui_chat_error *error)
{
    return xui_win32_demo_tests_run(&chat->state, history, error);
}

bool xui_win32_demo_receive(xui_win32_chat *chat, const char *packet, size_t size, bool streaming,
    bool *accepted, xui_chat_error *error)
{
    *accepted = false;
    return !chat->state.host.window || xui_win32_demo_apply_preview(&chat->state, packet, size, streaming,
        NULL, accepted, error);
}

xui_win32_chat *xui_win32_chat_open(const char *catalog, size_t catalog_size, const char *layout, size_t layout_size,
    xui_chat_settings_fn settings, void *context, xui_chat_mode mode, xui_chat_error *error)
{
    DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    const xui_win32_demo_config config = {.catalog = catalog, .layout = layout,
        .catalog_size = catalog_size, .layout_size = layout_size, .settings = settings, .settings_context = context,
        .embedded = true, .self_test = mode != XUI_CHAT_NORMAL, .conversation_test = mode == XUI_CHAT_TEST_CONVERSATION};
    HINSTANCE instance;
    xui_win32_chat *chat = NULL;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            window_class, &instance)) {
        set_error(error, "Could not locate the native chat window module");
        goto done;
    }
    chat = xui_win32_demo_create(instance, &config, error);
    if (!chat) goto done;
    if (config.self_test) {
        if (!xui_win32_demo_test(chat, true, error)) {
            xui_win32_chat_destroy(chat);
            chat = NULL;
        }
    } else {
        SetWindowPos(xui_win32_demo_host(chat)->window, NULL, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_SHOWWINDOW);
    }
done:
    leave_dpi_context(previous);
    return chat;
}

bool xui_win32_chat_step(xui_win32_chat *chat, xui_chat_error *error)
{
    DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    const bool stepped = xui_win32_host_step(xui_win32_demo_host(chat), xui_win32_demo_popup(chat), error);
    leave_dpi_context(previous);
    return stepped;
}

void xui_win32_chat_destroy(xui_win32_chat *chat)
{
    if (chat) xui_win32_demo_destroy(chat);
}

bool xui_win32_chat_closed(const xui_win32_chat *chat)
{
    return !xui_win32_demo_host_const(chat)->window;
}

bool xui_win32_chat_test_passed(const xui_win32_chat *chat)
{
    return xui_win32_demo_host_const(chat)->test_passed;
}

const char *xui_win32_chat_request(const xui_win32_chat *chat, size_t *size)
{
    const xui_win32_host *host = xui_win32_demo_host_const(chat);
    *size = host->pending_request_size;
    return host->pending_request;
}

void xui_win32_chat_clear_request(xui_win32_chat *chat)
{
    xui_win32_host_set_request(xui_win32_demo_host(chat), NULL, 0);
}

bool xui_win32_chat_take_cancel(xui_win32_chat *chat)
{
    xui_win32_host *host = xui_win32_demo_host(chat);
    bool requested = host->cancel_requested;
    host->cancel_requested = false;
    return requested;
}

bool xui_win32_chat_receive(xui_win32_chat *chat, const char *packet, size_t size, bool streaming,
    bool *accepted, xui_chat_error *error)
{
    DPI_AWARENESS_CONTEXT previous = enter_dpi_context();
    const bool received = xui_win32_demo_receive(chat, packet, size, streaming, accepted, error);
    leave_dpi_context(previous);
    return received;
}

typedef struct {
    xui_win32_history_paths paths;
    wchar_t *storage;
    char *catalog, *layout;
} history_files;

static bool load_history_paths(history_files *files, const wchar_t *catalog, bool need_route, xui_chat_error *error)
{
    static const wchar_t *const suffixes[] = {L".stop", L".select", L".preview", L".stream", L".cancel", L".wrap"};
    static const wchar_t route_prefix[] = L"/xui/", name_prefix[] = L"xui-history-";
    const size_t fields = sizeof(suffixes) / sizeof(*suffixes);
    const size_t catalog_length = wcslen(catalog);
    const wchar_t *token = L"";
    size_t token_length = 0;
    if (need_route) {
        const wchar_t *name = xui_win32_path_name(catalog);
        const wchar_t *extension = wcsrchr(name, L'.');
        if (!extension || extension == name) extension = name + wcslen(name);
        const size_t prefix = sizeof(name_prefix) / sizeof(*name_prefix) - 1;
        if ((size_t)(extension - name) < prefix || wcsncmp(name, name_prefix, prefix) != 0) {
            set_error(error, "Invalid xui settings route");
            return false;
        }
        token = name + prefix;
        token_length = (size_t)(extension - token);
    }
    const size_t route_units = need_route ? sizeof(route_prefix) / sizeof(*route_prefix) + token_length : 0;
    size_t extra = route_units;
    for (size_t i = 0; i < fields; ++i) extra += wcslen(suffixes[i]) + 1;
    const size_t max_units = SIZE_MAX / sizeof(wchar_t);
    if (extra > max_units || catalog_length > (max_units - extra) / fields) {
        set_error(error, "History paths are too long");
        return false;
    }
    files->storage = malloc((fields * catalog_length + extra) * sizeof(*files->storage));
    if (!files->storage) {
        set_error(error, "Could not allocate history paths");
        return false;
    }
    files->paths.catalog = catalog;
    const wchar_t **destinations[] = {&files->paths.stop, &files->paths.selection, &files->paths.preview,
        &files->paths.stream, &files->paths.cancel, &files->paths.wrap};
    wchar_t *next = files->storage;
    for (size_t i = 0; i < fields; ++i) {
        const size_t suffix_units = wcslen(suffixes[i]) + 1;
        *destinations[i] = next;
        memcpy(next, catalog, catalog_length * sizeof(*next));
        memcpy(next + catalog_length, suffixes[i], suffix_units * sizeof(*next));
        next += catalog_length + suffix_units;
    }
    files->paths.route = L"";
    if (need_route) {
        files->paths.route = next;
        const size_t prefix = sizeof(route_prefix) / sizeof(*route_prefix) - 1;
        memcpy(next, route_prefix, prefix * sizeof(*next));
        memcpy(next + prefix, token, token_length * sizeof(*next));
        next[prefix + token_length] = L'\0';
    }
    return true;
}

static bool load_history_files(history_files *files, const wchar_t *path, xui_win32_demo_config *config,
    xui_chat_error *error)
{
    if (!load_history_paths(files, path, config->settings_port != 0, error)) return false;
    if (xui_read_file(path, SIZE_MAX, &files->catalog, &config->catalog_size) != XUI_FILE_OK) {
        set_error(error, "Could not read the Codua history");
        return false;
    }
    wchar_t executable[32768];
    DWORD length = GetModuleFileNameW(NULL, executable, sizeof(executable) / sizeof(*executable));
    static const wchar_t layout_name[] = L"chat.layout.json";
    if (!length || length >= sizeof(executable) / sizeof(*executable)) {
        set_error(error, "Could not locate chat.layout.json");
        return false;
    }
    const size_t parent = (size_t)(xui_win32_path_name(executable) - executable);
    if (!parent || parent > (sizeof(executable) - sizeof(layout_name)) / sizeof(*executable)) {
        set_error(error, "Could not locate chat.layout.json");
        return false;
    }
    memcpy(executable + parent, layout_name, sizeof(layout_name));
    if (xui_read_file(executable, XUI_LAYOUT_MAX_BYTES, &files->layout, &config->layout_size) != XUI_FILE_OK ||
        !config->layout_size) {
        set_error(error, "Missing or invalid chat.layout.json beside xui_demo.exe");
        return false;
    }
    config->paths = &files->paths;
    config->catalog = files->catalog;
    config->layout = files->layout;
    return true;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous_instance, PWSTR command_line, int show)
{
    (void)previous_instance;
    (void)command_line;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int count = 0;
    wchar_t **args = CommandLineToArgvW(GetCommandLineW(), &count);
    const wchar_t *option = args && count >= 2 ? args[1] : L"";
    const bool self_test = wcscmp(option, L"--self-test") == 0;
    const bool conversation_test = wcscmp(option, L"--history-chat-self-test") == 0;
    const bool history_test = conversation_test || wcscmp(option, L"--history-self-test") == 0;
    const bool history = history_test || wcscmp(option, L"--history") == 0;
    xui_win32_chat *chat = NULL;
    xui_chat_error error = {0};
    history_files files = {0};
    unsigned short port = 0;
    int result = 1;
    if (!args || !(history ? (count == 3 || count == 4) && *args[2] : count == (self_test ? 2 : 1))) {
        set_error(&error, "Invalid xui command line");
        goto failed;
    }
    if (history && count == 4) {
        wchar_t *end;
        unsigned long parsed = wcstoul(args[3], &end, 10);
        if (!parsed || parsed > 65535 || *end) {
            set_error(&error, "Invalid xui settings port");
            goto failed;
        }
        port = (unsigned short)parsed;
    }
    xui_win32_demo_config config = {.settings_port = port,
        .self_test = self_test || history_test, .conversation_test = conversation_test};
    if (history && !load_history_files(&files, args[2], &config, &error)) goto failed;
    chat = xui_win32_demo_create(instance, &config, &error);
    free(files.layout);
    free(files.catalog);
    files.layout = files.catalog = NULL;
    if (!chat) goto failed;
    if (config.self_test && !xui_win32_demo_test(chat, history_test, &error)) goto failed;
    if (self_test) {
        puts("xui Win32 rendering and input checks passed");
        result = 0;
    } else if (!xui_win32_host_run(xui_win32_demo_host(chat),
            history_test ? SW_HIDE : history ? SW_SHOWNORMAL : show, &result, &error)) {
        goto failed;
    }
    goto done;
failed:
    fprintf(stderr, "%s\n", error.message);
    if (!self_test && !history) MessageBoxA(NULL, error.message, "xui", MB_OK | MB_ICONERROR);
done:
    xui_win32_chat_destroy(chat);
    free(files.layout);
    free(files.catalog);
    free(files.storage);
    if (args) LocalFree(args);
    return result;
}
