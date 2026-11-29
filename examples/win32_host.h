#ifndef XUI_WIN32_HOST_H
#define XUI_WIN32_HOST_H

#include "win32_chat.h"
#include "d3d11_renderer.h"
#include "win32_controls.h"
#include "chat_history.h"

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

/* These callbacks are installed only for the built-in self-tests. Replies are borrowed. */
typedef bool (*xui_win32_preview_check_fn)(void *context, const codua_chat_reply *reply, bool streaming,
    xui_chat_error *error);
typedef struct {
    void *context;
    xui_win32_preview_check_fn preview;
    bool (*tools_tick)(void *context, xui_chat_error *error);
    bool (*menu)(void *context, HWND popup, xui_chat_error *error);
} xui_win32_demo_checks;

typedef struct {
    xui_win32_host host;
    xui_win32_chat_controls controls;
    xui_ui *ui;
    xui_win32_input *input;
    codua_chat_session *session;
    codua_chat_history *history;
    codua_chat_view view;
    xui_win32_inspector *settings_inspector;
    xui_win32_workspace *workspace;
    wchar_t *workspace_root;
    const xui_win32_history_paths *paths;
    unsigned short settings_port;
    xui_chat_settings_fn settings;
    void *settings_context;
    bool self_test, conversation_test, embedded, wrap_published;
    xui_win32_palette palette_overrides[CODUA_THEME_COUNT];
    bool welcome_visible, sidebar_visible, history_collapsed;
    xui_win32_inspector_page inspector;
    char *last_stream;
    size_t last_stream_size;
    float dpi;
    int clicks, selections;
    xui_widget_id counter, selection;
    char *selected_node;
    bool widget_failed;
    int test_tools_phase, test_chat_stage;
    ULONGLONG test_tools_deadline;
    bool test_stream_seen, test_rounded_menu, rounded_menu_verified;
    char *test_copied_text;
    bool input_failed;
    xui_chat_error input_error;
    xui_win32_demo_checks checks;
} xui_win32_demo_state;

/* The caller passes a zero-initialized state and disposes it even if init fails. */
bool xui_win32_demo_state_init(xui_win32_demo_state *state, const xui_win32_demo_config *config,
    xui_color background);
void xui_win32_demo_state_dispose(xui_win32_demo_state *state);
bool xui_win32_demo_configure_widgets(xui_win32_demo_state *state);
bool xui_win32_demo_set_selected_node(xui_win32_demo_state *state, const char *id);
bool xui_win32_demo_replace_history(xui_win32_demo_state *state, const codua_chat_catalog *catalog);
bool xui_win32_demo_configure_chat(xui_win32_demo_state *state, const xui_win32_demo_config *config,
    xui_chat_error *error);
void xui_win32_demo_layout(xui_win32_demo_state *state, float width, float height, UINT dpi);
void xui_win32_demo_layout_window(xui_win32_demo_state *state);
unsigned xui_win32_demo_selected_profile(const xui_win32_demo_state *state);
bool xui_win32_demo_sync_chat(xui_win32_demo_state *state);
bool xui_win32_demo_show_rename(xui_win32_demo_state *state, bool editing);
bool xui_win32_demo_request_chat(xui_win32_demo_state *state, codua_chat_action action, const char *value,
    xui_chat_error *error);
void xui_win32_demo_insert_starter(xui_win32_demo_state *state, int id);
bool xui_win32_demo_set_workspace(xui_win32_demo_state *state, const wchar_t *root, xui_chat_error *error);
bool xui_win32_demo_refresh_workspace(xui_win32_demo_state *state, xui_chat_error *error);
bool xui_win32_demo_refresh_inspector(xui_win32_demo_state *state, bool from_button, xui_chat_error *error);
bool xui_win32_demo_refresh_history(xui_win32_demo_state *state, xui_chat_error *error);
enum { XUI_WIN32_FOCUS_COMPOSER = WM_APP + 1, XUI_WIN32_PICK_WORKSPACE = WM_APP + 2 };
bool xui_win32_demo_pick_workspace(xui_win32_demo_state *state, xui_chat_error *error);
bool xui_win32_demo_append_reference(xui_win32_demo_state *state, xui_chat_error *error);
bool xui_win32_demo_activate_inspector(xui_win32_demo_state *state, HTREEITEM item, bool mouse,
    xui_chat_error *error);
bool xui_win32_demo_inspector_notify(xui_win32_demo_state *state, NMHDR *notification, LRESULT *result,
    xui_chat_error *error);
bool xui_win32_demo_set_inspector(xui_win32_demo_state *state, xui_win32_inspector_page panel, xui_chat_error *error);
bool xui_win32_demo_editor_action(xui_win32_demo_state *state, codua_chat_action action, xui_chat_error *error);
bool xui_win32_demo_send_button(xui_win32_demo_state *state, xui_chat_error *error);
bool xui_win32_demo_transcript_contains(const xui_win32_demo_state *state, POINT local);
bool xui_win32_demo_transcript_menu(xui_win32_demo_state *state, POINT screen, bool *handled, xui_chat_error *error);
bool xui_win32_demo_shortcut(xui_win32_demo_state *state, const MSG *message, bool *handled, xui_chat_error *error);
bool xui_win32_demo_edit_palette(xui_win32_demo_state *state, const wchar_t *key, xui_chat_error *error);
bool xui_win32_demo_choose_theme(xui_win32_demo_state *state, xui_chat_error *error);
bool xui_win32_demo_confirm_delete(xui_win32_demo_state *state, xui_chat_error *error);
bool xui_win32_demo_history_actions(xui_win32_demo_state *state, xui_chat_error *error);
bool xui_win32_demo_classic_command(xui_win32_demo_state *state, HWND control, bool *handled, xui_chat_error *error);
bool xui_win32_demo_draw_frame(xui_win32_demo_state *state, bool present, bool *rendered, xui_chat_error *error);

bool xui_win32_demo_apply_preview(xui_win32_demo_state *state, const char *bytes, size_t size,
    bool streaming, const wchar_t *path, bool *accepted, xui_chat_error *error);
bool xui_win32_demo_read_preview(xui_win32_demo_state *state, bool streaming, bool *accepted,
    xui_chat_error *error);

xui_win32_chat *xui_win32_demo_create(HINSTANCE instance, const xui_win32_demo_config *config, xui_chat_error *error);
void xui_win32_demo_destroy(xui_win32_chat *chat);
xui_win32_host *xui_win32_demo_host(xui_win32_chat *chat);
const xui_win32_host *xui_win32_demo_host_const(const xui_win32_chat *chat);
bool xui_win32_demo_test(xui_win32_chat *chat, bool history, xui_chat_error *error);
HWND xui_win32_demo_popup(const xui_win32_chat *chat);
bool xui_win32_demo_receive(xui_win32_chat *chat, const char *packet, size_t size, bool streaming,
    bool *accepted, xui_chat_error *error);

void *xui_win32_demo_tests_create(xui_win32_demo_state *state, xui_chat_error *error);
void xui_win32_demo_tests_destroy(void *tests);
bool xui_win32_demo_tests_run(void *tests, bool history, xui_chat_error *error);

#ifdef __cplusplus
}
#endif
#endif
