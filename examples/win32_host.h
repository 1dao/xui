#ifndef XUI_WIN32_HOST_H
#define XUI_WIN32_HOST_H

#include "win32_chat.h"
#include "d3d11_renderer.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef bool (*xui_win32_host_dispatch_fn)(void *context, UINT message, WPARAM wparam, LPARAM lparam,
    LRESULT *result, xui_chat_error *error);
typedef bool (*xui_win32_host_shortcut_fn)(void *context, const MSG *message,
    bool *handled, xui_chat_error *error);

typedef struct {
    HWND window;
    HINSTANCE instance;
    bool embedded, history, self_test, failed;
    xui_chat_error error;
    char *pending_request;
    size_t pending_request_size;
    bool cancel_requested, test_passed;
    IDXGISwapChain1 *swap_chain;
    xui_d3d11_renderer *renderer;
    void *context;
    xui_win32_host_dispatch_fn dispatch;
    xui_win32_host_shortcut_fn shortcut;
} xui_win32_host;

bool xui_win32_host_open(xui_win32_host *host, HINSTANCE instance, xui_chat_error *error);
bool xui_win32_host_open_graphics(xui_win32_host *host, xui_chat_error *error);
void xui_win32_host_close(xui_win32_host *host);
void xui_win32_host_set_request(xui_win32_host *host, char *request, size_t size);
void *xui_win32_host_context(HWND window);
bool xui_win32_host_step(xui_win32_host *host, HWND popup, xui_chat_error *error);
bool xui_win32_host_run(xui_win32_host *host, int show, int *result, xui_chat_error *error);
HRESULT xui_win32_host_present(xui_win32_host *host, UINT interval);
HRESULT xui_win32_host_describe_swap_chain(const xui_win32_host *host, DXGI_SWAP_CHAIN_DESC1 *description);
bool xui_win32_host_verify_swap_retry(xui_win32_host *host, xui_chat_error *error);

/* The entry points use the same native host for the GUI example and Lua. */
typedef struct {
    const wchar_t *catalog, *stop, *selection, *preview, *stream, *cancel, *wrap, *route;
} xui_win32_history_paths;

typedef struct {
    const xui_win32_history_paths *paths;
    unsigned short settings_port;
    const char *catalog, *layout;
    size_t catalog_size, layout_size;
    xui_chat_settings_fn settings;
    void *settings_context;
    bool embedded, self_test, conversation_test;
} xui_win32_demo_config;

xui_win32_chat *xui_win32_demo_create(HINSTANCE instance, const xui_win32_demo_config *config, xui_chat_error *error);
void xui_win32_demo_destroy(xui_win32_chat *chat);
xui_win32_host *xui_win32_demo_host(xui_win32_chat *chat);
const xui_win32_host *xui_win32_demo_host_const(const xui_win32_chat *chat);
bool xui_win32_demo_test(xui_win32_chat *chat, bool history, xui_chat_error *error);
HWND xui_win32_demo_popup(const xui_win32_chat *chat);
bool xui_win32_demo_receive(xui_win32_chat *chat, const char *packet, size_t size, bool streaming,
    bool *accepted, xui_chat_error *error);

#ifdef __cplusplus
}
#endif
#endif
