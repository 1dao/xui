#ifndef XUI_APP_H
#define XUI_APP_H
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/* UTF-8. Lookups never create directories. Pass a single application name. */
bool xui_app_executable_dir(char *out, size_t capacity);
bool xui_app_resource_dir(char *out, size_t capacity);
bool xui_app_config_dir(const char *name, char *out, size_t capacity);
bool xui_app_cache_dir(const char *name, char *out, size_t capacity);
bool xui_app_is_bundle(void);
typedef enum { XUI_MESSAGE_INFO, XUI_MESSAGE_WARNING, XUI_MESSAGE_ERROR, XUI_MESSAGE_CONFIRM } xui_message_kind;
/* Call on the UI thread. Returns true for OK, false for cancel or error. */
bool xui_app_message(const char *title, const char *text, xui_message_kind kind);
#ifdef __cplusplus
}
#endif
#endif
