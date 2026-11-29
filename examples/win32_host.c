#define COBJMACROS
#include "win32_host.h"
#include "layout.h"
#include "win32.h"
#include "win32_workspace.h"
#include "utils.h"

#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static const wchar_t window_class[] = L"xui.demo";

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
