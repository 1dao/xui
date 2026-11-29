#ifndef XUI_WIN32_CHAT_H
#define XUI_WIN32_CHAT_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct xui_win32_chat xui_win32_chat;
typedef bool (*xui_chat_bytes_fn)(void *context, const char *data, size_t size);
typedef bool (*xui_chat_settings_fn)(void *context, const char *request, size_t size,
    xui_chat_bytes_fn reply, void *reply_context);

typedef enum { XUI_CHAT_NORMAL, XUI_CHAT_TEST_PREVIEW, XUI_CHAT_TEST_CONVERSATION } xui_chat_mode;
typedef struct { char message[256]; } xui_chat_error;

/* The caller owns the window and drives it on its creating thread. */
xui_win32_chat *xui_win32_chat_open(const char *catalog, size_t catalog_size, const char *layout, size_t layout_size,
    xui_chat_settings_fn settings, void *context, xui_chat_mode mode, xui_chat_error *error);
void xui_win32_chat_destroy(xui_win32_chat *chat);
bool xui_win32_chat_step(xui_win32_chat *chat, xui_chat_error *error);
bool xui_win32_chat_closed(const xui_win32_chat *chat);
bool xui_win32_chat_test_passed(const xui_win32_chat *chat);
const char *xui_win32_chat_request(const xui_win32_chat *chat, size_t *size);
void xui_win32_chat_clear_request(xui_win32_chat *chat);
bool xui_win32_chat_take_cancel(xui_win32_chat *chat);
bool xui_win32_chat_receive(xui_win32_chat *chat, const char *packet, size_t size, bool streaming,
    bool *accepted, xui_chat_error *error);

#ifdef __cplusplus
}
#endif
#endif
